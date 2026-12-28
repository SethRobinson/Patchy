#include <string_view>
#include "core/document.hpp"
#include "core/liquify.hpp"
#include "filters/filter_registry.hpp"
#include "filters/smart_filter_recipe_mapping.hpp"
#include "filters/smart_filter_renderer.hpp"
#include "core/document_depth.hpp"
#include "core/pixel_depth.hpp"
#include "core/pixel_tools.hpp"
#include "core/layer_metadata.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "core/warp_mesh.hpp"
#include "formats/document_trim.hpp"
#include "render/compositor.hpp"
#include "test_harness.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <exception>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>
#include "core_test_support.hpp"
#include "test_groups.hpp"

namespace {

using patchy::test::active_tool_layer;
using patchy::test::make_tool_document;
using patchy::test::solid_rgb;
using patchy::test::solid_rgba;
using patchy::test::tool_options;
using patchy::test::write_bmp_artifact;

patchy::Document make_filter_document() {
  patchy::Document document(32, 24, patchy::PixelFormat::rgb8());
  patchy::PixelBuffer pixels(32, 24, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(x * 8);
      px[1] = static_cast<std::uint8_t>(y * 10);
      px[2] = static_cast<std::uint8_t>(80 + (x + y) % 120);
    }
  }
  document.add_pixel_layer("Filter Source", std::move(pixels));
  return document;
}

void tool_flip_horizontal_changes_pixels_and_writes_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(255, 0, 0);
  CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{0, 0, 8, 48}, options).empty());
  CHECK(!patchy::flip_layer_horizontal(document, layer_id).empty());
  CHECK(document.find_layer(layer_id)->pixels().pixel(63, 10)[3] == 255);
  CHECK(document.find_layer(layer_id)->pixels().pixel(0, 10)[3] == 0);
  write_bmp_artifact("tool_flip_horizontal", document);
}

void tool_flip_vertical_changes_pixels_and_writes_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(0, 0, 255);
  CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{0, 0, 64, 8}, options).empty());
  CHECK(!patchy::flip_layer_vertical(document, layer_id).empty());
  CHECK(document.find_layer(layer_id)->pixels().pixel(10, 47)[3] == 255);
  CHECK(document.find_layer(layer_id)->pixels().pixel(10, 0)[3] == 0);
  write_bmp_artifact("tool_flip_vertical", document);
}

void document_crop_to_selection_changes_canvas_and_writes_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(255, 0, 180);
  CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{12, 8, 4, 4}, options).empty());
  CHECK(patchy::crop_document(document, patchy::Rect{8, 6, 32, 20}));
  CHECK(document.width() == 32);
  CHECK(document.height() == 20);
  const auto* px = document.find_layer(layer_id)->pixels().pixel(4, 2);
  CHECK(px[0] == 255);
  CHECK(px[1] == 0);
  CHECK(px[2] == 180);
  CHECK(px[3] == 255);
  write_bmp_artifact("document_crop", document);
}

void document_canvas_resize_expands_layers_for_editing() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(10, 90, 220);
  CHECK(!patchy::paint_brush(document, layer_id, 20, 20, options, false).empty());

  patchy::resize_canvas_and_layers(document, 96, 72);
  CHECK(document.width() == 96);
  CHECK(document.height() == 72);
  const auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  CHECK(layer->bounds().x == 0);
  CHECK(layer->bounds().y == 0);
  CHECK(layer->pixels().width() == 64);
  CHECK(layer->pixels().height() == 48);
  CHECK(layer->pixels().pixel(20, 20)[3] == 255);

  CHECK(!patchy::paint_brush(document, layer_id, 90, 66, options, false).empty());
  CHECK(layer->pixels().pixel(90, 66)[3] == 255);
  write_bmp_artifact("document_canvas_resize", document);
}

// The frame overload behind Crop to Selection (Advanced): the canvas becomes the frame
// (its top-left is the new origin), content translates accordingly, and
// canvas_resize_frame reproduces the anchor overload's placement.
void document_canvas_resize_to_frame_translates_by_its_origin() {
  const auto centered = patchy::canvas_resize_frame(patchy::Rect{0, 0, 8, 8}, patchy::CanvasAnchor::Center, 6, 6);
  CHECK(centered.x == 1 && centered.y == 1 && centered.width == 6 && centered.height == 6);
  // Bottom-right anchor on a selection frame: its bottom-right corner (6, 7) stays put.
  const auto pinned =
      patchy::canvas_resize_frame(patchy::Rect{2, 3, 4, 4}, patchy::CanvasAnchor::BottomRight, 6, 2);
  CHECK(pinned.x == 0 && pinned.y == 5 && pinned.width == 6 && pinned.height == 2);

  patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
  const auto& background = document.add_pixel_layer("Background", solid_rgb(8, 8, 255, 255, 255));
  const auto background_id = background.id();
  patchy::Layer sticker(document.allocate_layer_id(), "Sticker", solid_rgba(1, 1, 220, 10, 90, 255));
  const auto sticker_id = sticker.id();
  sticker.set_bounds(patchy::Rect{5, 5, 1, 1});
  document.add_layer(std::move(sticker));

  patchy::resize_canvas_to_frame(document, patchy::Rect{2, 2, 4, 4}, patchy::EditColor{12, 34, 56, 255});
  CHECK(document.width() == 4 && document.height() == 4);
  const auto* sticker_layer = document.find_layer(sticker_id);
  CHECK(sticker_layer != nullptr);
  CHECK(sticker_layer->bounds().x == 3 && sticker_layer->bounds().y == 3);
  const auto* background_layer = document.find_layer(background_id);
  CHECK(background_layer != nullptr);
  CHECK(background_layer->pixels().pixel(0, 0)[0] == 255);

  // The Background kept its off-canvas pixels (8 x 8 at -2, -2), so a frame reaching
  // past them exposes extension-colored pixels only beyond that: at (0, 0) of the new
  // 10 x 10 canvas, while (1, 1) is still the old white.
  patchy::resize_canvas_to_frame(document, patchy::Rect{-3, -3, 10, 10}, patchy::EditColor{12, 34, 56, 255});
  CHECK(document.width() == 10 && document.height() == 10);
  CHECK(sticker_layer->bounds().x == 6 && sticker_layer->bounds().y == 6);
  CHECK(background_layer->bounds().x == 0 && background_layer->bounds().y == 0);
  CHECK(background_layer->pixels().pixel(0, 0)[0] == 12);
  CHECK(background_layer->pixels().pixel(0, 0)[2] == 56);
  CHECK(background_layer->pixels().pixel(1, 1)[0] == 255);

  // A degenerate frame changes nothing.
  patchy::resize_canvas_to_frame(document, patchy::Rect{0, 0, 0, 5});
  CHECK(document.width() == 10 && document.height() == 10);
}

// Canvas Size's "delete layers fully off the canvas": a layer whose bounds miss the
// canvas goes, a partly visible one stays, layers without bounds (adjustments, never
// painted) stay, a group goes only when every child went, and the active layer is
// re-pointed when it was removed.
void document_remove_layers_outside_canvas() {
  patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(8, 8, 255, 255, 255));
  const auto make_sticker = [&document](const char* name, patchy::Rect bounds) {
    patchy::Layer layer(document.allocate_layer_id(), name,
                        solid_rgba(bounds.width, bounds.height, 220, 10, 90, 255));
    layer.set_bounds(bounds);
    return layer;
  };
  const auto add_sticker = [&document, make_sticker](const char* name, patchy::Rect bounds) {
    auto layer = make_sticker(name, bounds);
    const auto id = layer.id();
    document.add_layer(std::move(layer));
    return id;
  };
  const auto inside_id = add_sticker("Inside", patchy::Rect{1, 1, 2, 2});
  const auto partly_id = add_sticker("Partly", patchy::Rect{7, 7, 3, 3});
  const auto outside_id = add_sticker("Outside", patchy::Rect{8, 0, 2, 2});
  const auto negative_id = add_sticker("Negative", patchy::Rect{-4, -4, 4, 4});
  patchy::Layer unpainted(document.allocate_layer_id(), "Unpainted", patchy::PixelBuffer());
  const auto unpainted_id = unpainted.id();
  document.add_layer(std::move(unpainted));
  patchy::Layer adjustment(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
  const auto adjustment_id = adjustment.id();
  document.add_layer(std::move(adjustment));

  patchy::Layer mixed(document.allocate_layer_id(), "Mixed", patchy::LayerKind::Group);
  const auto mixed_id = mixed.id();
  auto mixed_in = make_sticker("Mixed in", patchy::Rect{3, 3, 2, 2});
  const auto mixed_in_id = mixed_in.id();
  auto mixed_out = make_sticker("Mixed out", patchy::Rect{20, 20, 2, 2});
  const auto mixed_out_id = mixed_out.id();
  mixed.add_child(std::move(mixed_in));
  mixed.add_child(std::move(mixed_out));
  document.add_layer(std::move(mixed));

  patchy::Layer gone(document.allocate_layer_id(), "Gone", patchy::LayerKind::Group);
  const auto gone_id = gone.id();
  gone.add_child(make_sticker("Gone child", patchy::Rect{-9, 0, 1, 1}));
  gone.add_child(make_sticker("Gone child 2", patchy::Rect{0, 8, 5, 5}));
  document.add_layer(std::move(gone));

  patchy::Layer empty_group(document.allocate_layer_id(), "Empty folder", patchy::LayerKind::Group);
  const auto empty_group_id = empty_group.id();
  document.add_layer(std::move(empty_group));

  document.set_active_layer(outside_id);
  // Outside, Negative, Mixed out, and the Gone group (counted once).
  CHECK(patchy::remove_layers_outside_canvas(document) == 4);
  CHECK(document.find_layer(inside_id) != nullptr);
  CHECK(document.find_layer(partly_id) != nullptr);
  CHECK(document.find_layer(outside_id) == nullptr);
  CHECK(document.find_layer(negative_id) == nullptr);
  CHECK(document.find_layer(unpainted_id) != nullptr);
  CHECK(document.find_layer(adjustment_id) != nullptr);
  CHECK(document.find_layer(mixed_id) != nullptr);
  CHECK(document.find_layer(mixed_in_id) != nullptr);
  CHECK(document.find_layer(mixed_out_id) == nullptr);
  CHECK(document.find_layer(gone_id) == nullptr);
  CHECK(document.find_layer(empty_group_id) != nullptr);
  CHECK(document.active_layer_id().has_value());
  CHECK(document.find_layer(*document.active_layer_id()) != nullptr);
  CHECK(patchy::remove_layers_outside_canvas(document) == 0);
}

// The layer crop gives every pixel layer canvas-sized bounds, so after a cropping resize
// nothing tests as off the canvas. Deleting against the frame first is what works.
void document_remove_layers_outside_frame_before_cropping_resize() {
  const auto build = [](patchy::LayerId& inside_id, patchy::LayerId& outside_id, patchy::LayerId& group_id) {
    patchy::Document document(20, 20, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_rgb(20, 20, 255, 255, 255));
    const auto make_sticker = [&document](const char* name, patchy::Rect bounds) {
      patchy::Layer layer(document.allocate_layer_id(), name,
                          solid_rgba(bounds.width, bounds.height, 220, 10, 90, 255));
      layer.set_bounds(bounds);
      return layer;
    };
    auto inside = make_sticker("Inside", patchy::Rect{3, 3, 4, 4});
    inside_id = inside.id();
    document.add_layer(std::move(inside));
    auto outside = make_sticker("Outside", patchy::Rect{14, 14, 4, 4});
    outside_id = outside.id();
    document.add_layer(std::move(outside));
    patchy::Layer group(document.allocate_layer_id(), "Gone", patchy::LayerKind::Group);
    group_id = group.id();
    group.add_child(make_sticker("Gone child", patchy::Rect{0, 12, 3, 3}));
    document.add_layer(std::move(group));
    return document;
  };
  const patchy::Rect frame{2, 2, 8, 8};
  patchy::LayerId inside_id{};
  patchy::LayerId outside_id{};
  patchy::LayerId group_id{};

  auto document = build(inside_id, outside_id, group_id);
  CHECK(patchy::remove_layers_outside_canvas(document, frame) == 2);
  patchy::resize_canvas_to_frame(document, frame, patchy::EditColor{255, 255, 255, 255}, true);
  CHECK(document.width() == 8 && document.height() == 8);
  CHECK(document.find_layer(inside_id) != nullptr);
  CHECK(document.find_layer(outside_id) == nullptr);
  CHECK(document.find_layer(group_id) == nullptr);
  CHECK(patchy::remove_layers_outside_canvas(document) == 0);

  // The order this replaces: crop first, and the off-canvas layers survive as
  // canvas-sized transparent ones.
  auto cropped_first = build(inside_id, outside_id, group_id);
  patchy::resize_canvas_to_frame(cropped_first, frame, patchy::EditColor{255, 255, 255, 255}, true);
  CHECK(patchy::remove_layers_outside_canvas(cropped_first) == 0);
  CHECK(cropped_first.find_layer(outside_id) != nullptr);
}

// An 8 x 6 document whose only layer is the Background by the background_layer rule (opaque
// RGB, canvas-sized, position locked), under `name`. The image-pixels lock is not one the
// Background status carries, so it must survive a release.
[[nodiscard]] patchy::Document background_rule_document(const char* name) {
  patchy::Document document(8, 6, patchy::PixelFormat::rgb8());
  auto& background = document.add_pixel_layer(name, solid_rgb(8, 6, 200, 100, 50));
  patchy::set_layer_lock_flags(background, patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels |
                                               patchy::kLayerLockImagePixels);
  return document;
}

[[nodiscard]] const patchy::Layer* document_background(const patchy::Document& document) {
  return patchy::background_layer(document.layers(), document.width(), document.height());
}

// GitHub issue 701. A canvas resize that keeps the layers' pixels (Crop with Delete Cropped
// Pixels off, Canvas Size without its layer crop) and leaves the Background reaching beyond
// the new canvas makes it an ordinary layer that still holds every pixel: the Background
// locks cleared, the caller's name, only translated. It used to keep its name and locks
// while no longer matching the Background rule.
void document_canvas_resize_keeping_pixels_releases_background() {
  constexpr auto kBackgroundLocks = patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels |
                                    patchy::kLayerLockArtboardAutonest;
  const patchy::EditColor fill{12, 34, 56, 255};

  // The canvas shrinks on every side.
  auto shrunk = background_rule_document("Background");
  CHECK(document_background(shrunk) != nullptr);
  patchy::resize_canvas_to_frame(shrunk, patchy::Rect{2, 1, 4, 3}, fill, false, "Layer 0");
  CHECK(shrunk.width() == 4 && shrunk.height() == 3);
  CHECK(document_background(shrunk) == nullptr);
  {
    const auto& layer = std::as_const(shrunk).layers().front();
    CHECK(layer.name() == "Layer 0");
    CHECK(patchy::layer_lock_flags(layer) == patchy::kLayerLockImagePixels);
    CHECK(layer.bounds() == (patchy::Rect{-2, -1, 8, 6}));
    CHECK(layer.pixels().width() == 8 && layer.pixels().height() == 6);
    CHECK(layer.pixels().format().channels == 3U);
    CHECK(layer.pixels().pixel(0, 0)[0] == 200 && layer.pixels().pixel(7, 5)[2] == 50);
  }

  // A core caller without a name (the artboard canvas fit) releases the locks and leaves
  // the name alone.
  auto unnamed = background_rule_document("Background");
  patchy::resize_canvas_to_frame(unnamed, patchy::Rect{2, 1, 4, 3}, fill, false);
  CHECK(document_background(unnamed) == nullptr);
  CHECK(std::as_const(unnamed).layers().front().name() == "Background");
  CHECK((patchy::layer_lock_flags(std::as_const(unnamed).layers().front()) & kBackgroundLocks) == 0U);

  // Smaller on the left and bottom, larger on the top and right: the released layer is only
  // translated, so the new canvas area beside it is transparent, not filled.
  auto mixed = background_rule_document("Background");
  patchy::resize_canvas_to_frame(mixed, patchy::Rect{2, -2, 10, 4}, fill, false, "Layer 0");
  CHECK(mixed.width() == 10 && mixed.height() == 4);
  CHECK(document_background(mixed) == nullptr);
  {
    const auto& layer = std::as_const(mixed).layers().front();
    CHECK(layer.name() == "Layer 0");
    CHECK((patchy::layer_lock_flags(layer) & kBackgroundLocks) == 0U);
    CHECK(layer.bounds() == (patchy::Rect{-2, 2, 8, 6}));
    CHECK(layer.pixels().width() == 8 && layer.pixels().height() == 6);
    CHECK(layer.pixels().pixel(0, 0)[0] == 200);
  }

  // A layer that is only named "Background" (unlocked, as an opened flat image's) is not
  // the Background: nothing is released or renamed, and it keeps its pixels as before.
  patchy::Document flat(8, 6, patchy::PixelFormat::rgb8());
  flat.add_pixel_layer("Background", solid_rgb(8, 6, 200, 100, 50));
  CHECK(document_background(flat) == nullptr);
  patchy::resize_canvas_to_frame(flat, patchy::Rect{2, 1, 4, 3}, fill, false, "Layer 0");
  CHECK(std::as_const(flat).layers().front().name() == "Background");
  CHECK(std::as_const(flat).layers().front().bounds() == (patchy::Rect{-2, -1, 8, 6}));
}

// The cases that keep the Background (GitHub issue 701): a pixel-keeping resize that only
// grows the canvas fills the new area, and a resize that crops the layers cuts it to the
// canvas. Both go by the Background rule, not the layer's name: a PSD from a translated
// Photoshop, Flatten Image in a translated Patchy and a script's flatten() name it otherwise,
// and such a Background used to be left unfilled and stop being one.
void document_canvas_resize_keeps_background_when_it_fits_the_canvas() {
  const patchy::EditColor fill{12, 34, 56, 255};
  const auto full_locks = patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels |
                          patchy::kLayerLockImagePixels;
  for (const char* name : {"Background", "Hintergrund"}) {
    // Grown on every side, pixels kept.
    auto grown = background_rule_document(name);
    patchy::resize_canvas_to_frame(grown, patchy::Rect{-2, -2, 12, 10}, fill, false, "Layer 0");
    CHECK(grown.width() == 12 && grown.height() == 10);
    const auto* background = document_background(grown);
    CHECK(background != nullptr);
    if (background != nullptr) {
      CHECK(background->name() == name);
      CHECK(patchy::layer_lock_flags(*background) == full_locks);
      CHECK(background->pixels().format().channels == 3U);
      CHECK(background->pixels().pixel(0, 0)[0] == 12 && background->pixels().pixel(0, 0)[2] == 56);
      CHECK(background->pixels().pixel(2, 2)[0] == 200);
      CHECK(background->pixels().pixel(11, 9)[1] == 34);
    }

    // Shrunk with the layer crop: cut to the canvas.
    auto cropped = background_rule_document(name);
    patchy::resize_canvas_to_frame(cropped, patchy::Rect{2, 1, 4, 3}, fill, true, "Layer 0");
    background = document_background(cropped);
    CHECK(background != nullptr);
    if (background != nullptr) {
      CHECK(background->name() == name);
      CHECK(patchy::layer_lock_flags(*background) == full_locks);
      CHECK(background->pixels().width() == 4 && background->pixels().height() == 3);
      CHECK(background->pixels().pixel(0, 0)[0] == 200);
    }

    // Shrunk on one side and grown on another with the layer crop: cut and filled.
    auto cut_and_filled = background_rule_document(name);
    patchy::resize_canvas_to_frame(cut_and_filled, patchy::Rect{2, -2, 10, 4}, fill, true, "Layer 0");
    background = document_background(cut_and_filled);
    CHECK(background != nullptr);
    if (background != nullptr) {
      CHECK(background->pixels().width() == 10 && background->pixels().height() == 4);
      CHECK(background->pixels().pixel(0, 0)[0] == 12);
      CHECK(background->pixels().pixel(0, 2)[0] == 200);
      CHECK(background->pixels().pixel(9, 3)[0] == 12);
    }

    // The crops that cut every layer keep it too: expanding, rotated and perspective.
    auto expanded = background_rule_document(name);
    CHECK(patchy::crop_document(expanded, patchy::Rect{-2, -2, 6, 6}, fill));
    background = document_background(expanded);
    CHECK(background != nullptr);
    if (background != nullptr) {
      CHECK(background->pixels().pixel(0, 0)[0] == 12 && background->pixels().pixel(2, 2)[0] == 200);
    }
    auto rotated = background_rule_document(name);
    CHECK(patchy::crop_document(rotated, patchy::Rect{1, 1, 6, 4}, 30.0, fill));
    CHECK(document_background(rotated) != nullptr);
    auto perspective = background_rule_document(name);
    CHECK(patchy::perspective_crop_document(perspective, {1.0, 0.0, 7.0, 1.0, 6.0, 5.0, 0.0, 4.0}, 6, 4, fill));
    CHECK(document_background(perspective) != nullptr);
  }

  // A transparent fill (artboard canvas growth) cannot keep a Background opaque: the layer
  // named "Background" still widens, with an alpha channel, and its Background locks go.
  auto transparent = background_rule_document("Background");
  patchy::resize_canvas_to_frame(transparent, patchy::Rect{-2, -2, 12, 10}, patchy::EditColor{0, 0, 0, 0}, false);
  CHECK(document_background(transparent) == nullptr);
  {
    const auto& layer = std::as_const(transparent).layers().front();
    CHECK(layer.name() == "Background");
    CHECK(patchy::layer_lock_flags(layer) == patchy::kLayerLockImagePixels);
    CHECK(layer.bounds() == (patchy::Rect{0, 0, 12, 10}));
    CHECK(layer.pixels().format().channels == 4U);
    CHECK(layer.pixels().pixel(0, 0)[3] == 0 && layer.pixels().pixel(2, 2)[3] == 255);
  }
}

void document_canvas_resize_honors_anchor_and_extension_color() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  const auto& background = document.add_pixel_layer("Background", solid_rgb(4, 4, 255, 255, 255));
  const auto background_id = background.id();
  patchy::Layer sticker(document.allocate_layer_id(), "Sticker", solid_rgba(1, 1, 220, 10, 90, 255));
  const auto sticker_id = sticker.id();
  sticker.set_bounds(patchy::Rect{1, 1, 1, 1});
  document.add_layer(std::move(sticker));

  patchy::resize_canvas_and_layers(document, 6, 6, patchy::CanvasAnchor::Center,
                                      patchy::EditColor{12, 34, 56, 255});
  CHECK(document.width() == 6);
  CHECK(document.height() == 6);

  const auto* background_layer = document.find_layer(background_id);
  CHECK(background_layer != nullptr);
  CHECK(background_layer->pixels().pixel(0, 0)[0] == 12);
  CHECK(background_layer->pixels().pixel(0, 0)[1] == 34);
  CHECK(background_layer->pixels().pixel(0, 0)[2] == 56);
  CHECK(background_layer->pixels().pixel(1, 1)[0] == 255);

  const auto* sticker_layer = document.find_layer(sticker_id);
  CHECK(sticker_layer != nullptr);
  CHECK(sticker_layer->bounds().x == 2);
  CHECK(sticker_layer->bounds().y == 2);
  CHECK(sticker_layer->pixels().width() == 1);
  CHECK(sticker_layer->pixels().height() == 1);
  CHECK(sticker_layer->pixels().pixel(0, 0)[0] == 220);
  CHECK(sticker_layer->pixels().pixel(0, 0)[1] == 10);
  CHECK(sticker_layer->pixels().pixel(0, 0)[2] == 90);
  CHECK(sticker_layer->pixels().pixel(0, 0)[3] == 255);
}

void document_canvas_resize_preserves_offcanvas_layers_and_masks() {
  for (const auto anchor : {patchy::CanvasAnchor::TopLeft, patchy::CanvasAnchor::Center,
                            patchy::CanvasAnchor::BottomRight}) {
    for (const auto size : {4, 12}) {
      patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
      patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
      const auto group_id = group.id();
      patchy::LayerMask mask;
      mask.bounds = {-4, -3, 18, 16};
      mask.pixels = patchy::PixelBuffer(18, 16, patchy::PixelFormat::gray8());
      mask.pixels.clear(173);
      group.set_mask(mask);
      patchy::Layer child(document.allocate_layer_id(), "Offcanvas", solid_rgba(16, 14, 91, 73, 55, 127));
      const auto child_id = child.id();
      child.set_bounds({-3, -2, 16, 14});
      child.set_mask(mask);
      group.children().push_back(std::move(child));
      // Include a hidden layer wholly outside even the expanded canvas.
      patchy::Layer outside(document.allocate_layer_id(), "Outside", solid_rgb(2, 3, 17, 29, 41));
      const auto outside_id = outside.id();
      outside.set_bounds({30, 40, 2, 3});
      outside.set_visible(false);
      group.children().push_back(std::move(outside));
      document.add_layer(std::move(group));
      const auto background_id = document.add_pixel_layer("Background", solid_rgb(8, 8, 10, 20, 30)).id();
      const auto original = document;
      const int offset = anchor == patchy::CanvasAnchor::TopLeft ? 0
                       : anchor == patchy::CanvasAnchor::Center ? (size - 8) / 2 : size - 8;
      patchy::resize_canvas_and_layers(document, size, size, anchor);
      CHECK(document.width() == size && document.height() == size);
      for (const auto id : {child_id, outside_id}) {
        const auto& before = *original.find_layer(id);
        const auto& after = *std::as_const(document).find_layer(id);
        CHECK(after.bounds().x == before.bounds().x + offset);
        CHECK(after.bounds().y == before.bounds().y + offset);
        CHECK(after.bounds().width == before.bounds().width);
        CHECK(after.bounds().height == before.bounds().height);
        CHECK(after.pixels().format() == before.pixels().format());
        CHECK(std::ranges::equal(after.pixels().data(), before.pixels().data()));
      }
      for (const auto id : {child_id, group_id}) {
        const auto& after = *std::as_const(document).find_layer(id)->mask();
        CHECK(after.bounds.x == mask.bounds.x + offset);
        CHECK(after.bounds.y == mask.bounds.y + offset);
        CHECK(after.bounds.width == mask.bounds.width);
        CHECK(after.bounds.height == mask.bounds.height);
        CHECK(std::ranges::equal(after.pixels.data(), std::as_const(mask.pixels).data()));
      }
      // Shrink then re-expand: the Background's original edges must survive too.
      patchy::resize_canvas_and_layers(document, 8, 8, anchor);
      const auto& background = *std::as_const(document).find_layer(background_id);
      for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
          CHECK(background.pixels().pixel(x - background.bounds().x, y - background.bounds().y)[0] == 10);
        }
      }
    }
  }
}

void document_canvas_resize_explicitly_crops_layers_and_masks() {
  patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  const auto group_id = group.id();
  patchy::LayerMask mask;
  mask.bounds = {-2, -2, 12, 12};
  mask.pixels = patchy::PixelBuffer(12, 12, patchy::PixelFormat::gray8());
  mask.pixels.clear(173);
  group.set_mask(mask);
  patchy::Layer child(document.allocate_layer_id(), "Paint", solid_rgba(12, 12, 91, 73, 55, 127));
  const auto child_id = child.id();
  child.set_bounds(mask.bounds);
  child.set_mask(mask);
  group.children().push_back(std::move(child));
  document.add_layer(std::move(group));
  patchy::resize_canvas_and_layers(document, 4, 4, patchy::CanvasAnchor::Center,
                                   patchy::EditColor{255, 255, 255, 255}, true);
  const auto& cropped = *std::as_const(document).find_layer(child_id);
  CHECK(cropped.bounds().x == 0 && cropped.bounds().y == 0);
  CHECK(cropped.pixels().width() == 4 && cropped.pixels().height() == 4);
  CHECK(cropped.pixels().pixel(3, 3)[0] == 91);
  for (const auto id : {child_id, group_id}) {
    const auto& cropped_mask = *std::as_const(document).find_layer(id)->mask();
    CHECK(cropped_mask.bounds.x == 0 && cropped_mask.bounds.y == 0);
    CHECK(cropped_mask.pixels.width() == 4 && cropped_mask.pixels.height() == 4);
    CHECK(*cropped_mask.pixels.pixel(3, 3) == 173);
  }
  patchy::resize_canvas_and_layers(document, 8, 8, patchy::CanvasAnchor::Center);
  const auto& restored = *std::as_const(document).find_layer(child_id);
  CHECK(restored.bounds().x == 2 && restored.bounds().y == 2);
  CHECK(restored.pixels().width() == 4 && restored.pixels().height() == 4);
}

void crop_document_expanding_rect_grows_canvas() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  const auto background_id = document.add_pixel_layer("Background", solid_rgb(4, 4, 200, 100, 50)).id();
  patchy::Layer sticker(document.allocate_layer_id(), "Sticker", solid_rgba(2, 2, 220, 10, 90, 255));
  const auto sticker_id = sticker.id();
  sticker.set_bounds(patchy::Rect{2, 2, 2, 2});
  document.add_layer(std::move(sticker));

  // Degenerate rects refuse before touching anything.
  CHECK(!patchy::crop_document(document, patchy::Rect{0, 0, 0, 5}, patchy::EditColor{0, 0, 0, 255}));

  // Rect {1,1,5,5} keeps 3x3 of the old canvas and adds 2px of new area on
  // both axes past the right/bottom edges.
  CHECK(patchy::crop_document(document, patchy::Rect{1, 1, 5, 5}, patchy::EditColor{12, 34, 56, 255}));
  CHECK(document.width() == 5);
  CHECK(document.height() == 5);

  const auto* background = document.find_layer(background_id);
  CHECK(background != nullptr);
  // An opaque extension color keeps the Background rgb8, rebuilt canvas-sized
  // with the fill under the exposed area (the canvas-resize fill rules).
  CHECK(background->pixels().format().channels == 3);
  CHECK(background->pixels().width() == 5);
  CHECK(background->pixels().height() == 5);
  CHECK(background->pixels().pixel(0, 0)[0] == 200);
  CHECK(background->pixels().pixel(4, 4)[0] == 12);
  CHECK(background->pixels().pixel(4, 4)[1] == 34);
  CHECK(background->pixels().pixel(4, 4)[2] == 56);

  const auto* sticker_layer = document.find_layer(sticker_id);
  CHECK(sticker_layer != nullptr);
  // Ordinary layers keep tight buffers: content translated by (-1,-1), the new
  // canvas area stays implicit transparency outside the bounds.
  CHECK(sticker_layer->bounds().x == 1);
  CHECK(sticker_layer->bounds().y == 1);
  CHECK(sticker_layer->bounds().width == 2);
  CHECK(sticker_layer->bounds().height == 2);
  CHECK(sticker_layer->pixels().width() == 2);
  CHECK(sticker_layer->pixels().pixel(0, 0)[3] == 255);
}

void crop_document_expanding_rect_with_translucent_fill_promotes_background() {
  patchy::Document document(3, 3, patchy::PixelFormat::rgb8());
  const auto background_id = document.add_pixel_layer("Background", solid_rgb(3, 3, 10, 20, 30)).id();
  CHECK(patchy::crop_document(document, patchy::Rect{0, 0, 4, 4}, patchy::EditColor{0, 0, 0, 0}));
  const auto* background = document.find_layer(background_id);
  CHECK(background != nullptr);
  CHECK(background->pixels().format().channels == 4);
  CHECK(background->pixels().pixel(0, 0)[0] == 10);
  CHECK(background->pixels().pixel(0, 0)[3] == 255);
  CHECK(background->pixels().pixel(3, 3)[3] == 0);
}

void crop_document_mixed_crop_and_expand_shifts_masks_and_channels() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  auto& paint_layer = document.add_pixel_layer("Paint", solid_rgb(4, 4, 100, 110, 120));
  const auto paint_id = paint_layer.id();
  patchy::PixelBuffer mask_pixels(2, 2, patchy::PixelFormat::gray8());
  mask_pixels.clear(200);
  paint_layer.set_mask(patchy::LayerMask{patchy::Rect{1, 1, 2, 2}, std::move(mask_pixels), 0, false});

  patchy::PixelBuffer alpha(4, 4, patchy::PixelFormat::gray8());
  alpha.clear(7);
  document.add_channel(patchy::DocumentChannel(document.allocate_channel_id(), "Alpha",
                                               patchy::DocumentChannelKind::Alpha, std::move(alpha)));
  patchy::PixelBuffer spot(4, 4, patchy::PixelFormat::gray8());
  spot.clear(9);
  document.add_channel(patchy::DocumentChannel(document.allocate_channel_id(), "Spot",
                                               patchy::DocumentChannelKind::Spot, std::move(spot)));

  // Negative x plus width past the right edge: old content shifts +2 in x.
  CHECK(patchy::crop_document(document, patchy::Rect{-2, 0, 8, 4}, patchy::EditColor{255, 255, 255, 255}));
  CHECK(document.width() == 8);
  CHECK(document.height() == 4);

  const auto* paint = document.find_layer(paint_id);
  CHECK(paint != nullptr);
  CHECK(paint->bounds().x == 2);
  CHECK(paint->bounds().y == 0);
  CHECK(paint->bounds().width == 4);
  CHECK(paint->mask().has_value());
  CHECK(paint->mask()->bounds.x == 3);
  CHECK(paint->mask()->bounds.y == 1);
  CHECK(paint->mask()->bounds.width == 2);
  CHECK(*std::as_const(paint->mask()->pixels).pixel(0, 0) == 200);

  // Channels rebuild at the new canvas: alpha new area fills 0, spot 255.
  CHECK(std::as_const(document).channels()[0].pixels().width() == 8);
  CHECK(*std::as_const(document.channels()[0]).pixels().pixel(0, 0) == 0);
  CHECK(*std::as_const(document.channels()[0]).pixels().pixel(2, 0) == 7);
  CHECK(*std::as_const(document.channels()[1]).pixels().pixel(0, 0) == 255);
  CHECK(*std::as_const(document.channels()[1]).pixels().pixel(2, 0) == 9);
}

void crop_document_rotated_rect_straightens_content() {
  // Exact 90-degree spin: bilinear samples land on pixel centers, so the
  // rotated crop is an exact pixel permutation (counterclockwise contents).
  patchy::Document document(5, 5, patchy::PixelFormat::rgb8());
  auto marked = solid_rgb(5, 5, 10, 20, 30);
  auto* marker = marked.pixel(3, 1);
  marker[0] = 200;
  marker[1] = 90;
  marker[2] = 40;
  const auto background_id = document.add_pixel_layer("Background", std::move(marked)).id();
  CHECK(patchy::crop_document(document, patchy::Rect{0, 0, 5, 5}, 90.0, patchy::EditColor{1, 2, 3, 255}));
  CHECK(document.width() == 5);
  CHECK(document.height() == 5);
  const auto* background = document.find_layer(background_id);
  CHECK(background != nullptr);
  CHECK(background->pixels().pixel(1, 1)[0] == 200);
  CHECK(background->pixels().pixel(1, 1)[1] == 90);
  CHECK(background->pixels().pixel(0, 0)[0] == 10);

  // A 45-degree spin rotates the square's corners out of the source: the
  // Background shows the extension fill there, an ordinary opaque layer gains
  // alpha and goes transparent, and both keep their content at the center.
  patchy::Document tilted(4, 4, patchy::PixelFormat::rgb8());
  const auto tilted_background_id = tilted.add_pixel_layer("Background", solid_rgb(4, 4, 100, 110, 120)).id();
  patchy::Layer sticker(tilted.allocate_layer_id(), "Sticker", solid_rgb(4, 4, 5, 6, 7));
  const auto sticker_id = sticker.id();
  sticker.set_bounds(patchy::Rect{0, 0, 4, 4});
  tilted.add_layer(std::move(sticker));
  CHECK(patchy::crop_document(tilted, patchy::Rect{0, 0, 4, 4}, 45.0, patchy::EditColor{1, 2, 3, 255}));
  const auto* tilted_background = tilted.find_layer(tilted_background_id);
  CHECK(tilted_background != nullptr);
  CHECK(tilted_background->pixels().pixel(0, 0)[0] == 1);
  CHECK(tilted_background->pixels().pixel(0, 0)[1] == 2);
  CHECK(tilted_background->pixels().pixel(2, 2)[0] == 100);
  const auto* sticker_layer = tilted.find_layer(sticker_id);
  CHECK(sticker_layer != nullptr);
  CHECK(sticker_layer->pixels().format().channels == 4);
  CHECK(sticker_layer->pixels().pixel(0, 0)[3] == 0);
  CHECK(sticker_layer->pixels().pixel(2, 2)[3] == 255);
  CHECK(sticker_layer->pixels().pixel(2, 2)[0] == 5);
}

// Perspective Crop (GitHub issue 328): a document whose Background shows a grid of
// solid cells photographed through a known homography (each pixel colored by the
// cell its center falls in after the inverse map) rectifies back onto the grid.
// Every cell center lands on its own color at 8, 16 and 32 bits.
void perspective_crop_document_rectifies_quad_onto_rectangle() {
  const std::array<double, 8> quad{20.0, 15.0, 100.0, 25.0, 110.0, 90.0, 10.0, 80.0};
  constexpr std::int32_t kOutWidth = 60;
  constexpr std::int32_t kOutHeight = 40;
  constexpr std::int32_t kCell = 10;
  const auto forward = patchy::homography_from_rect_to_quad(0.0, 0.0, kOutWidth, kOutHeight, quad);
  CHECK(forward.has_value());
  const auto inverse = patchy::invert_homography(*forward);
  CHECK(inverse.has_value());
  const auto cell_color = [](std::int32_t cx, std::int32_t cy) {
    return std::array<float, 4>{30.0F * static_cast<float>(cx) + 20.0F, 50.0F * static_cast<float>(cy) + 30.0F,
                                128.0F, 255.0F};
  };
  for (const auto format : {patchy::PixelFormat::rgb8(), patchy::PixelFormat::rgb16(), patchy::PixelFormat::rgbf32()}) {
    const auto domain =
        format.bit_depth == patchy::BitDepth::Float32 ? patchy::DeepDomain::Linear : patchy::DeepDomain::Encoded;
    patchy::PixelBuffer photo(120, 100, format);
    for (std::int32_t y = 0; y < photo.height(); ++y) {
      for (std::int32_t x = 0; x < photo.width(); ++x) {
        const auto uv = patchy::apply_homography(*inverse, x + 0.5, y + 0.5);
        std::array<float, 4> color{5.0F, 5.0F, 5.0F, 255.0F};
        if (uv[0] >= 0.0 && uv[1] >= 0.0 && uv[0] < kOutWidth && uv[1] < kOutHeight) {
          color = cell_color(static_cast<std::int32_t>(uv[0]) / kCell, static_cast<std::int32_t>(uv[1]) / kCell);
        }
        patchy::store_rgba_row(photo, y, x, 1, domain, color);
      }
    }
    patchy::Document document(120, 100, format);
    const auto background_id = document.add_pixel_layer("Background", std::move(photo)).id();
    CHECK(patchy::perspective_crop_document(document, quad, kOutWidth, kOutHeight, patchy::EditColor{1, 2, 3, 255}));
    CHECK(document.width() == kOutWidth);
    CHECK(document.height() == kOutHeight);
    const auto* background = document.find_layer(background_id);
    CHECK(background != nullptr);
    const auto& pixels = std::as_const(*background).pixels();
    CHECK(pixels.format().bit_depth == format.bit_depth);
    CHECK(pixels.width() == kOutWidth);
    CHECK(pixels.height() == kOutHeight);
    for (std::int32_t cy = 0; cy < kOutHeight / kCell; ++cy) {
      for (std::int32_t cx = 0; cx < kOutWidth / kCell; ++cx) {
        std::array<float, 4> got{};
        patchy::load_rgba_row(pixels, cy * kCell + kCell / 2, cx * kCell + kCell / 2, 1, domain, got);
        const auto want = cell_color(cx, cy);
        for (std::size_t c = 0; c < 3U; ++c) {
          CHECK(std::abs(got[c] - want[c]) < 0.51F);
        }
      }
    }
  }
}

// A quad reaching past the canvas brings in the Background's extension color there,
// and transparency on an ordinary layer (the rotated crop's fill rules); an
// axis-aligned quad the size of its output copies pixels exactly, like crop_document.
void perspective_crop_document_fills_beyond_canvas_and_copies_rectangles() {
  patchy::Document document(40, 40, patchy::PixelFormat::rgb8());
  const auto background_id = document.add_pixel_layer("Background", solid_rgb(40, 40, 100, 110, 120)).id();
  patchy::Layer sticker(document.allocate_layer_id(), "Sticker", solid_rgb(40, 40, 5, 6, 7));
  const auto sticker_id = sticker.id();
  sticker.set_bounds(patchy::Rect{0, 0, 40, 40});
  document.add_layer(std::move(sticker));
  const std::array<double, 8> wide{-20.0, 0.0, 40.0, 0.0, 40.0, 40.0, -20.0, 40.0};
  CHECK(patchy::perspective_crop_document(document, wide, 60, 40, patchy::EditColor{1, 2, 3, 255}));
  const auto* background = document.find_layer(background_id);
  CHECK(background != nullptr);
  CHECK(background->pixels().pixel(5, 20)[0] == 1);
  CHECK(background->pixels().pixel(5, 20)[2] == 3);
  CHECK(background->pixels().pixel(40, 20)[0] == 100);
  const auto* sticker_layer = document.find_layer(sticker_id);
  CHECK(sticker_layer != nullptr);
  const auto sticker_bounds = sticker_layer->bounds();
  CHECK(sticker_bounds.x == 20);
  CHECK(sticker_layer->pixels().format().channels == 4);
  CHECK(sticker_layer->pixels().pixel(10, 20)[0] == 5);
  CHECK(sticker_layer->pixels().pixel(10, 20)[3] == 255);

  const auto build = [] {
    patchy::Document marked_document(48, 32, patchy::PixelFormat::rgb8());
    auto marked = solid_rgb(48, 32, 10, 20, 30);
    for (std::int32_t i = 0; i < 20; ++i) {
      auto* marker = marked.pixel(9 + i, 7 + (i % 15));
      marker[0] = static_cast<std::uint8_t>(40 + i * 9);
      marker[1] = 90;
    }
    (void)marked_document.add_pixel_layer("Background", std::move(marked));
    return marked_document;
  };
  auto cropped = build();
  auto rectified = build();
  CHECK(patchy::crop_document(cropped, patchy::Rect{8, 6, 32, 20}, patchy::EditColor{1, 2, 3, 255}));
  const std::array<double, 8> rect_quad{8.0, 6.0, 40.0, 6.0, 40.0, 26.0, 8.0, 26.0};
  CHECK(patchy::perspective_crop_document(rectified, rect_quad, 32, 20, patchy::EditColor{1, 2, 3, 255}));
  const auto cropped_pixels = std::as_const(cropped.layers().front()).pixels().data();
  const auto rectified_pixels = std::as_const(rectified.layers().front()).pixels().data();
  CHECK(cropped_pixels.size() == rectified_pixels.size());
  CHECK(std::equal(cropped_pixels.begin(), cropped_pixels.end(), rectified_pixels.begin()));
}

// Type stays live under a parallelogram (an affine map composes its transform), and
// rasterizes under true perspective; a folded quad or a zero size changes nothing.
void perspective_crop_document_text_rules_and_refusals() {
  const auto build = [] {
    patchy::Document document(40, 40, patchy::PixelFormat::rgb8());
    (void)document.add_pixel_layer("Background", solid_rgb(40, 40, 200, 200, 200));
    patchy::Layer text(document.allocate_layer_id(), "Hello", solid_rgba(10, 6, 0, 0, 0, 255));
    text.set_bounds(patchy::Rect{12, 12, 10, 6});
    text.metadata()[patchy::kLayerMetadataText] = "Hello";
    document.add_layer(std::move(text));
    return document;
  };
  auto skewed = build();
  const std::array<double, 8> parallelogram{6.0, 4.0, 36.0, 4.0, 34.0, 34.0, 4.0, 34.0};
  CHECK(patchy::perspective_crop_document(skewed, parallelogram, 30, 30, patchy::EditColor{255, 255, 255, 255}));
  CHECK(patchy::layer_is_text(skewed.layers().back()));
  CHECK(skewed.layers().back().metadata().contains(patchy::kLayerMetadataTextTransform));

  auto tilted = build();
  const std::array<double, 8> trapezoid{10.0, 4.0, 30.0, 4.0, 38.0, 36.0, 2.0, 36.0};
  CHECK(patchy::perspective_crop_document(tilted, trapezoid, 30, 30, patchy::EditColor{255, 255, 255, 255}));
  CHECK(!patchy::layer_is_text(tilted.layers().back()));
  CHECK(!std::as_const(tilted.layers().back()).pixels().empty());

  auto untouched = build();
  const std::array<double, 8> folded{0.0, 0.0, 30.0, 30.0, 30.0, 0.0, 0.0, 30.0};
  CHECK(!patchy::perspective_crop_quad_is_convex(folded));
  CHECK(!patchy::perspective_crop_document(untouched, folded, 30, 30, patchy::EditColor{255, 255, 255, 255}));
  CHECK(!patchy::perspective_crop_document(untouched, trapezoid, 0, 30, patchy::EditColor{255, 255, 255, 255}));
  CHECK(untouched.width() == 40);
  CHECK(patchy::layer_is_text(untouched.layers().back()));

  const auto size = patchy::perspective_crop_auto_size(trapezoid);
  CHECK(size[0] == 28);
  CHECK(size[1] == 33);
}

void crop_document_contained_rect_matches_two_arg_overload() {
  const auto build = [] {
    auto document = make_tool_document();
    const auto layer_id = active_tool_layer(document);
    auto options = tool_options(255, 0, 180);
    CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{12, 8, 6, 5}, options).empty());
    return document;
  };
  auto legacy = build();
  auto expanded = build();
  CHECK(patchy::crop_document(legacy, patchy::Rect{8, 6, 32, 20}));
  CHECK(patchy::crop_document(expanded, patchy::Rect{8, 6, 32, 20}, patchy::EditColor{1, 2, 3, 255}));
  CHECK(legacy.width() == expanded.width());
  CHECK(legacy.height() == expanded.height());
  const auto legacy_pixels = std::as_const(*legacy.find_layer(active_tool_layer(legacy))).pixels().data();
  const auto expanded_pixels = std::as_const(*expanded.find_layer(active_tool_layer(expanded))).pixels().data();
  CHECK(legacy_pixels.size() == expanded_pixels.size());
  CHECK(std::equal(legacy_pixels.begin(), legacy_pixels.end(), expanded_pixels.begin()));
}

// The rect trim_bounds keeps (a function, so CHECK sees one argument).
std::optional<patchy::Rect> trim_kept(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) {
  return patchy::Rect{x, y, width, height};
}

// Image > Trim (GitHub issue 297): a transparent canvas with two stickers.
patchy::Document make_trim_sticker_document() {
  patchy::Document document(20, 16, patchy::PixelFormat::rgba8());
  patchy::Layer first(document.allocate_layer_id(), "First", solid_rgba(4, 3, 200, 30, 40, 255));
  first.set_bounds(patchy::Rect{5, 4, 4, 3});
  document.add_layer(std::move(first));
  patchy::Layer second(document.allocate_layer_id(), "Second", solid_rgba(2, 2, 20, 30, 200, 128));
  second.set_bounds(patchy::Rect{12, 9, 2, 2});
  document.add_layer(std::move(second));
  return document;
}

// A white Background with a red block and a blue band along the bottom two rows.
patchy::Document make_trim_color_document() {
  patchy::Document document(20, 16, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(20, 16, 255, 255, 255));
  patchy::Layer block(document.allocate_layer_id(), "Block", solid_rgba(5, 5, 220, 20, 20, 255));
  block.set_bounds(patchy::Rect{3, 2, 5, 5});
  document.add_layer(std::move(block));
  patchy::Layer band(document.allocate_layer_id(), "Band", solid_rgba(20, 2, 20, 40, 220, 255));
  band.set_bounds(patchy::Rect{0, 14, 20, 2});
  document.add_layer(std::move(band));
  return document;
}

void trim_bounds_transparent_pixels_and_side_subsets() {
  const auto document = make_trim_sticker_document();
  const auto composite = patchy::flatten_document_for_trim(document);
  CHECK(patchy::trim_composite_has_transparency(composite));
  const auto basis = patchy::TrimBasis::TransparentPixels;
  CHECK(patchy::trim_bounds(composite, basis, {}) == trim_kept(5, 4, 9, 7));
  CHECK(patchy::trim_bounds(composite, basis, {true, false, false, false}) ==
        trim_kept(0, 4, 20, 12));
  CHECK(patchy::trim_bounds(composite, basis, {false, true, false, false}) ==
        trim_kept(0, 0, 20, 11));
  CHECK(patchy::trim_bounds(composite, basis, {false, false, true, true}) ==
        trim_kept(5, 0, 9, 16));
  CHECK(patchy::trim_bounds(composite, basis, {false, false, false, false}) ==
        trim_kept(0, 0, 20, 16));
  // The transparent top-left corner matches every transparent pixel too.
  CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}) ==
        trim_kept(5, 4, 9, 7));

  auto cropped = document;
  CHECK(patchy::crop_document(cropped, patchy::Rect{5, 4, 9, 7}));
  CHECK(cropped.width() == 9);
  CHECK(cropped.height() == 7);
  CHECK(patchy::trim_bounds(patchy::flatten_document_for_trim(cropped), basis, {}) ==
        trim_kept(0, 0, 9, 7));
}

void trim_bounds_corner_colors_match_exactly() {
  const auto document = make_trim_color_document();
  const auto composite = patchy::flatten_document_for_trim(document);
  CHECK(!patchy::trim_composite_has_transparency(composite));
  // Top left is white: everything not white is the block and the band.
  CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}) ==
        trim_kept(0, 2, 20, 14));
  // Bottom right is blue: only the band rows go.
  CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::BottomRightColor, {}) ==
        trim_kept(0, 0, 20, 14));
  CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::BottomRightColor, {true, false, true, true}) ==
        trim_kept(0, 0, 20, 16));
  CHECK(patchy::parse_trim_basis("topLeft") == std::optional{patchy::TrimBasis::TopLeftColor});
  CHECK(patchy::parse_trim_basis("bottomRight") == std::optional{patchy::TrimBasis::BottomRightColor});
  CHECK(patchy::parse_trim_basis("transparent") == std::optional{patchy::TrimBasis::TransparentPixels});
  CHECK(!patchy::parse_trim_basis("TopLeft").has_value());
}

void trim_bounds_uniform_images_leave_nothing() {
  patchy::Document flat(12, 9, patchy::PixelFormat::rgb8());
  flat.add_pixel_layer("Background", solid_rgb(12, 9, 40, 50, 60));
  const auto flat_composite = patchy::flatten_document_for_trim(flat);
  CHECK(!patchy::trim_bounds(flat_composite, patchy::TrimBasis::TopLeftColor, {}).has_value());
  CHECK(!patchy::trim_bounds(flat_composite, patchy::TrimBasis::BottomRightColor, {}).has_value());

  patchy::Document empty(12, 9, patchy::PixelFormat::rgba8());
  empty.add_pixel_layer("Layer 1", solid_rgba(12, 9, 0, 0, 0, 0));
  const auto empty_composite = patchy::flatten_document_for_trim(empty);
  CHECK(patchy::trim_composite_has_transparency(empty_composite));
  CHECK(!patchy::trim_bounds(empty_composite, patchy::TrimBasis::TransparentPixels, {}).has_value());
}

// 16 and 32-bit documents trim on the composite at their depth: a red value one 16-bit
// step below white (the same byte at 8 bits) still counts as a different color.
void trim_bounds_deep_documents_compare_at_depth() {
  for (const auto depth : {patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto stickers = make_trim_sticker_document();
    patchy::convert_document_depth(stickers, depth);
    const auto sticker_composite = patchy::flatten_document_for_trim(stickers);
    CHECK(sticker_composite.format().bit_depth == depth);
    CHECK(patchy::trim_bounds(sticker_composite, patchy::TrimBasis::TransparentPixels, {}) ==
          trim_kept(5, 4, 9, 7));

    auto colors = make_trim_color_document();
    patchy::convert_document_depth(colors, depth);
    CHECK(patchy::trim_bounds(patchy::flatten_document_for_trim(colors), patchy::TrimBasis::BottomRightColor, {}) ==
          trim_kept(0, 0, 20, 14));
  }

  patchy::Document near_white(12, 9, patchy::PixelFormat::rgb8());
  const auto background_id = near_white.add_pixel_layer("Background", solid_rgb(12, 9, 255, 255, 255)).id();
  patchy::convert_document_depth(near_white, patchy::BitDepth::UInt16);
  auto& pixels = near_white.find_layer(background_id)->pixels();
  const std::array<float, 4> pixel{255.0F - 1.0F / 257.0F, 255.0F, 255.0F, 255.0F};
  patchy::store_rgba_row(pixels, 6, 7, 1, patchy::DeepDomain::Encoded, pixel);
  CHECK(patchy::trim_bounds(patchy::flatten_document_for_trim(near_white), patchy::TrimBasis::TopLeftColor, {}) ==
        trim_kept(7, 6, 1, 1));
}

// A JPEG-like white border: every channel 0..8 below white in a fixed pattern (the top-left
// pixel exactly white) around a dark block at {6, 5, 8, 6}.
patchy::Document make_trim_noisy_border_document() {
  patchy::PixelBuffer pixels(24, 18, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      const auto noise = (x * 7 + y * 13) % 9;
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(255 - noise);
      px[1] = static_cast<std::uint8_t>(255 - (noise + 3) % 9);
      px[2] = static_cast<std::uint8_t>(255 - (noise + 5) % 9);
    }
  }
  patchy::Document document(24, 18, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", std::move(pixels));
  patchy::Layer block(document.allocate_layer_id(), "Block", solid_rgba(8, 6, 40, 60, 90, 255));
  block.set_bounds(patchy::Rect{6, 5, 8, 6});
  document.add_layer(std::move(block));
  return document;
}

// Trim's Tolerance (GitHub issue 297): a noisy border trims only with a tolerance that
// covers its noise; tolerance 0 is the exact match it always was.
void trim_bounds_tolerance_cuts_noisy_borders() {
  const auto composite = patchy::flatten_document_for_trim(make_trim_noisy_border_document());
  const auto basis = patchy::TrimBasis::TopLeftColor;
  CHECK(patchy::trim_bounds(composite, basis, {}) == trim_kept(0, 0, 24, 18));
  CHECK(patchy::trim_bounds(composite, basis, {}, 0) == trim_kept(0, 0, 24, 18));
  CHECK(patchy::trim_bounds(composite, basis, {}, 8) == trim_kept(6, 5, 8, 6));
  CHECK(patchy::trim_bounds(composite, basis, {}, 255) == std::nullopt);
  CHECK(patchy::trim_bounds(composite, basis, {}, 7) != trim_kept(6, 5, 8, 6));
  CHECK(patchy::trim_bounds(composite, basis, {true, false, false, false}, 8) == trim_kept(0, 5, 24, 13));
  // Out-of-range tolerances clamp.
  CHECK(patchy::trim_bounds(composite, basis, {}, -5) == trim_kept(0, 0, 24, 18));

  // The existing fixtures keep their exact results at tolerance 0.
  const auto colors = patchy::flatten_document_for_trim(make_trim_color_document());
  CHECK(patchy::trim_bounds(colors, patchy::TrimBasis::TopLeftColor, {}, 0) == trim_kept(0, 2, 20, 14));
  const auto stickers = patchy::flatten_document_for_trim(make_trim_sticker_document());
  CHECK(patchy::trim_bounds(stickers, patchy::TrimBasis::TransparentPixels, {}, 0) == trim_kept(5, 4, 9, 7));
}

// Transparent Pixels with a tolerance cuts a faint halo (alpha 6) around an opaque block.
void trim_bounds_tolerance_cuts_faint_alpha() {
  patchy::Document document(16, 12, patchy::PixelFormat::rgba8());
  patchy::Layer halo(document.allocate_layer_id(), "Halo", solid_rgba(10, 9, 0, 0, 0, 6));
  halo.set_bounds(patchy::Rect{2, 1, 10, 9});
  document.add_layer(std::move(halo));
  patchy::Layer block(document.allocate_layer_id(), "Block", solid_rgba(6, 5, 200, 30, 40, 255));
  block.set_bounds(patchy::Rect{4, 3, 6, 5});
  document.add_layer(std::move(block));
  const auto composite = patchy::flatten_document_for_trim(document);
  const auto basis = patchy::TrimBasis::TransparentPixels;
  CHECK(patchy::trim_bounds(composite, basis, {}) == trim_kept(2, 1, 10, 9));
  CHECK(patchy::trim_bounds(composite, basis, {}, 5) == trim_kept(2, 1, 10, 9));
  CHECK(patchy::trim_bounds(composite, basis, {}, 6) == trim_kept(4, 3, 6, 5));
  // A transparent corner widens the same way.
  CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}, 6) == trim_kept(4, 3, 6, 5));
}

// The tolerance is in 8-bit units on 16 and 32-bit documents too (display-encoded, as the
// Magic Wand compares them).
void trim_bounds_tolerance_deep_documents() {
  for (const auto depth : {patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto document = make_trim_noisy_border_document();
    patchy::convert_document_depth(document, depth);
    const auto composite = patchy::flatten_document_for_trim(document);
    CHECK(composite.format().bit_depth == depth);
    CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}) == trim_kept(0, 0, 24, 18));
    // 32-bit round-trips through linear light, so leave it a hair of headroom.
    const auto tolerance = depth == patchy::BitDepth::UInt16 ? 8 : 9;
    CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}, tolerance) == trim_kept(6, 5, 8, 6));
    CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}, 6) != trim_kept(6, 5, 8, 6));
  }

  // A 16-bit step finer than 8 bits: 8.5 8-bit units off white is outside tolerance 8.
  patchy::Document near_white(12, 9, patchy::PixelFormat::rgb8());
  const auto background_id = near_white.add_pixel_layer("Background", solid_rgb(12, 9, 255, 255, 255)).id();
  patchy::convert_document_depth(near_white, patchy::BitDepth::UInt16);
  auto& pixels = near_white.find_layer(background_id)->pixels();
  const std::array<float, 4> pixel{255.0F - 8.5F, 255.0F, 255.0F, 255.0F};
  patchy::store_rgba_row(pixels, 6, 7, 1, patchy::DeepDomain::Encoded, pixel);
  const auto composite = patchy::flatten_document_for_trim(near_white);
  CHECK(patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}, 8) == trim_kept(7, 6, 1, 1));
  CHECK(!patchy::trim_bounds(composite, patchy::TrimBasis::TopLeftColor, {}, 9).has_value());
}

void document_image_resize_scales_layers_and_writes_artifact() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(64, 48, 255, 255, 255));
  patchy::Layer sticker(document.allocate_layer_id(), "Sticker", solid_rgba(4, 4, 230, 20, 150, 255));
  const auto sticker_id = sticker.id();
  sticker.set_bounds(patchy::Rect{10, 5, 4, 4});
  document.add_layer(std::move(sticker));

  patchy::resize_image_and_layers(document, 128, 96);
  CHECK(document.width() == 128);
  CHECK(document.height() == 96);
  const auto* layer = document.find_layer(sticker_id);
  CHECK(layer != nullptr);
  CHECK(layer->bounds().x == 20);
  CHECK(layer->bounds().y == 10);
  CHECK(layer->bounds().width == 8);
  CHECK(layer->bounds().height == 8);
  CHECK(layer->pixels().width() == 8);
  CHECK(layer->pixels().height() == 8);
  const auto* px = layer->pixels().pixel(4, 4);
  CHECK(px[0] == 230);
  CHECK(px[1] == 20);
  CHECK(px[2] == 150);
  CHECK(px[3] == 255);
  write_bmp_artifact("document_image_resize", document);

  // The method reaches every layer: Nearest Neighbor doubles a 2x2 checker into hard
  // 2x2 blocks, where the default (Automatic -> Bicubic Smoother) would blend the edges.
  patchy::Document checker_document(2, 2, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer checker(2, 2, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 2; ++y) {
    for (std::int32_t x = 0; x < 2; ++x) {
      auto* pixel = checker.pixel(x, y);
      const std::uint8_t value = (x + y) % 2 == 0 ? 0 : 255;
      pixel[0] = pixel[1] = pixel[2] = value;
      pixel[3] = 255;
    }
  }
  checker_document.add_pixel_layer("Checker", std::move(checker));
  auto blended = checker_document;
  patchy::resize_image_and_layers(checker_document, 4, 4, patchy::ResampleMethod::NearestNeighbor);
  patchy::resize_image_and_layers(blended, 4, 4);
  CHECK(checker_document.width() == 4 && checker_document.height() == 4);
  bool blended_has_midtone = false;
  for (std::int32_t y = 0; y < 4; ++y) {
    for (std::int32_t x = 0; x < 4; ++x) {
      const auto* nearest = std::as_const(checker_document).layers().front().pixels().pixel(x, y);
      const std::uint8_t expected = ((x / 2) + (y / 2)) % 2 == 0 ? 0 : 255;
      CHECK(nearest[0] == expected && nearest[3] == 255);
      const auto* soft = std::as_const(blended).layers().front().pixels().pixel(x, y);
      blended_has_midtone = blended_has_midtone || (soft[0] != 0 && soft[0] != 255);
    }
  }
  CHECK(blended_has_midtone);
}

void document_rotate_clockwise_changes_canvas_and_writes_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(255, 120, 0);
  CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{0, 0, 8, 6}, options).empty());
  patchy::rotate_document_clockwise(document);
  CHECK(document.width() == 48);
  CHECK(document.height() == 64);
  CHECK(document.find_layer(layer_id)->pixels().pixel(47, 0)[3] == 255);
  CHECK(document.find_layer(layer_id)->pixels().pixel(0, 0)[3] == 0);
  write_bmp_artifact("document_rotate_clockwise", document);
}

// A 90-degree clockwise turn through the arbitrary path is the exact Rotate Right result:
// pixel centers land on pixel centers, so the bilinear sampler degenerates to a copy. This
// also pins the sign convention (positive = clockwise on screen).
void document_rotate_arbitrary_quarter_turn_matches_rotate_right() {
  auto rotated = make_tool_document();
  const auto layer_id = active_tool_layer(rotated);
  auto options = tool_options(255, 120, 0);
  CHECK(!patchy::fill_rect(rotated, layer_id, patchy::Rect{0, 0, 8, 6}, options).empty());
  auto quarter = rotated;
  patchy::rotate_document_clockwise(quarter);
  CHECK(patchy::rotate_document_arbitrary(rotated, 90.0, patchy::EditColor{255, 255, 255, 255}));
  CHECK(rotated.width() == quarter.width());
  CHECK(rotated.height() == quarter.height());
  CHECK(rotated.width() == 48);
  CHECK(rotated.height() == 64);
  const auto* arbitrary_layer = rotated.find_layer(layer_id);
  const auto* quarter_layer = quarter.find_layer(layer_id);
  CHECK(arbitrary_layer != nullptr);
  CHECK(quarter_layer != nullptr);
  CHECK(arbitrary_layer->bounds().x == quarter_layer->bounds().x);
  CHECK(arbitrary_layer->bounds().y == quarter_layer->bounds().y);
  CHECK(arbitrary_layer->bounds().width == quarter_layer->bounds().width);
  CHECK(arbitrary_layer->bounds().height == quarter_layer->bounds().height);
  const auto& arbitrary_pixels = arbitrary_layer->pixels();
  const auto& quarter_pixels = quarter_layer->pixels();
  CHECK(arbitrary_pixels.width() == quarter_pixels.width());
  CHECK(arbitrary_pixels.height() == quarter_pixels.height());
  CHECK(arbitrary_pixels.format().channels == quarter_pixels.format().channels);
  std::size_t mismatches = 0;
  for (std::int32_t y = 0; y < quarter_pixels.height(); ++y) {
    for (std::int32_t x = 0; x < quarter_pixels.width(); ++x) {
      const auto* a = arbitrary_pixels.pixel(x, y);
      const auto* q = quarter_pixels.pixel(x, y);
      for (std::int32_t channel = 0; channel < quarter_pixels.format().channels; ++channel) {
        mismatches += a[channel] != q[channel] ? 1U : 0U;
      }
    }
  }
  CHECK(mismatches == 0);
  // The top-left fill ends up top-right after a clockwise turn, like Rotate Right.
  CHECK(arbitrary_pixels.pixel(47, 0)[3] == 255);
  CHECK(arbitrary_pixels.pixel(0, 0)[3] == 0);
  write_bmp_artifact("document_rotate_arbitrary_quarter", rotated);
}

void document_rotate_arbitrary_expands_canvas_to_fit() {
  auto document = make_tool_document();
  CHECK(document.width() == 64);
  CHECK(document.height() == 48);
  // 30 degrees counterclockwise: 64 cos30 + 48 sin30 = 79.4, 64 sin30 + 48 cos30 = 73.6.
  CHECK(patchy::rotate_document_arbitrary(document, -30.0, patchy::EditColor{255, 255, 255, 255}));
  CHECK(document.width() == 79);
  CHECK(document.height() == 74);
  // Sub-threshold angles are a no-op, and a whole turn is too.
  CHECK(patchy::rotate_document_arbitrary(document, 0.0, patchy::EditColor{255, 255, 255, 255}));
  CHECK(patchy::rotate_document_arbitrary(document, 360.0, patchy::EditColor{255, 255, 255, 255}));
  CHECK(document.width() == 79);
  CHECK(document.height() == 74);
  write_bmp_artifact("document_rotate_arbitrary_30", document);
}

// GitHub issue 889: a folder's own masks turn, flip and crop with the canvas, as the masks of
// the layers inside it do. Every folder of the test document has a layer beside it with the same
// masks, so what happens to the layer's mask is the expected result for the folder's.
patchy::LayerMask folder_test_mask(patchy::Rect bounds, std::uint8_t default_color) {
  patchy::PixelBuffer pixels(bounds.width, bounds.height, patchy::PixelFormat::gray8());
  for (std::int32_t y = 0; y < bounds.height; ++y) {
    for (std::int32_t x = 0; x < bounds.width; ++x) {
      *pixels.pixel(x, y) = static_cast<std::uint8_t>((x * 37 + y * 91 + 20) % 256);
    }
  }
  return patchy::LayerMask{bounds, std::move(pixels), default_color, false};
}

patchy::LayerVectorMask folder_test_vector_mask(patchy::Rect bounds) {
  patchy::LiveShapeParams params;
  params.kind = patchy::LiveShapeKind::Rectangle;
  params.left = bounds.x;
  params.top = bounds.y;
  params.right = bounds.x + bounds.width;
  params.bottom = bounds.y + bounds.height;
  params.index = 0;
  patchy::populate_live_shape_box_corners(params);
  patchy::LayerVectorMask mask;
  mask.path.subpaths = patchy::generate_live_shape_subpaths(params);
  return mask;
}

// Outer holds Inner (which holds a leaf) and a leaf; each folder's masks are also on a leaf:
// Outer's on "Outer Twin", Inner's on "Inner Twin". Both twins sit at the top level.
patchy::Document masked_folder_document(bool vector_masks) {
  constexpr std::int32_t kWidth = 40;
  constexpr std::int32_t kHeight = 24;
  const auto canvas = patchy::Rect::from_size(kWidth, kHeight);
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paper", solid_rgba(kWidth, kHeight, 250, 250, 250, 255));

  const auto add_masks = [&](patchy::Layer& layer, patchy::Rect mask, std::uint8_t default_color,
                             patchy::Rect vector) {
    layer.set_mask(folder_test_mask(mask, default_color));
    if (vector_masks) {
      layer.set_vector_mask(folder_test_vector_mask(vector));
      patchy::update_vector_mask_raster(layer, canvas);
    }
  };
  const auto leaf = [&](const char* name, patchy::Rect bounds, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    patchy::Layer layer(document.allocate_layer_id(), name, solid_rgba(bounds.width, bounds.height, r, g, b, 255));
    layer.set_bounds(bounds);
    return layer;
  };
  const patchy::Rect outer_mask{5, 3, 20, 14};
  const patchy::Rect outer_vector{8, 2, 24, 18};
  const patchy::Rect inner_mask{18, 9, 7, 5};
  const patchy::Rect inner_vector{10, 6, 22, 12};

  patchy::Layer inner(document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  inner.add_child(leaf("Inner Paint", patchy::Rect{9, 4, 22, 15}, 30, 90, 220));
  add_masks(inner, inner_mask, 255, inner_vector);
  patchy::Layer outer(document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  auto masked_paint = leaf("Outer Paint", patchy::Rect{2, 2, 30, 18}, 220, 40, 30);
  masked_paint.set_mask(folder_test_mask(patchy::Rect{4, 5, 11, 9}, 0));
  outer.add_child(std::move(masked_paint));
  outer.add_child(std::move(inner));
  add_masks(outer, outer_mask, 0, outer_vector);
  document.add_layer(std::move(outer));

  auto outer_twin = leaf("Outer Twin", canvas, 1, 2, 3);
  add_masks(outer_twin, outer_mask, 0, outer_vector);
  outer_twin.set_visible(false);
  document.add_layer(std::move(outer_twin));
  auto inner_twin = leaf("Inner Twin", canvas, 1, 2, 3);
  add_masks(inner_twin, inner_mask, 255, inner_vector);
  inner_twin.set_visible(false);
  document.add_layer(std::move(inner_twin));
  return document;
}

bool same_mask(const patchy::Layer& left, const patchy::Layer& right) {
  if (!left.mask().has_value() || !right.mask().has_value()) {
    return false;
  }
  const auto& a = *left.mask();
  const auto& b = *right.mask();
  const auto a_bytes = a.pixels.data();
  const auto b_bytes = b.pixels.data();
  return a.bounds == b.bounds && a.default_color == b.default_color &&
         std::equal(a_bytes.begin(), a_bytes.end(), b_bytes.begin(), b_bytes.end());
}

bool same_vector_mask(const patchy::Layer& left, const patchy::Layer& right) {
  if (left.vector_mask() == nullptr || right.vector_mask() == nullptr) {
    return false;
  }
  const auto& a = *left.vector_mask();
  const auto& b = *right.vector_mask();
  const auto a_bytes = a.cache.data();
  const auto b_bytes = b.cache.data();
  return a.path == b.path && a.cache_bounds == b.cache_bounds &&
         std::equal(a_bytes.begin(), a_bytes.end(), b_bytes.begin(), b_bytes.end());
}

struct FolderMaskOperation {
  const char* name;
  std::function<void(patchy::Document&)> run;
};

std::vector<FolderMaskOperation> folder_mask_operations() {
  const patchy::EditColor fill{255, 255, 255, 255};
  return {
      {"rotate clockwise", [](patchy::Document& d) { patchy::rotate_document_clockwise(d); }},
      {"rotate counterclockwise", [](patchy::Document& d) { patchy::rotate_document_counterclockwise(d); }},
      {"rotate 180", [](patchy::Document& d) { patchy::rotate_document_180(d); }},
      {"flip horizontal", [](patchy::Document& d) { patchy::flip_document_horizontal(d); }},
      {"flip vertical", [](patchy::Document& d) { patchy::flip_document_vertical(d); }},
      {"crop", [](patchy::Document& d) { CHECK(patchy::crop_document(d, patchy::Rect{7, 4, 20, 12})); }},
      {"crop past the masks", [](patchy::Document& d) { CHECK(patchy::crop_document(d, patchy::Rect{30, 18, 8, 5})); }},
      {"expanding crop",
       [fill](patchy::Document& d) { CHECK(patchy::crop_document(d, patchy::Rect{-6, 5, 50, 30}, fill)); }},
      {"rotated crop",
       [fill](patchy::Document& d) { CHECK(patchy::crop_document(d, patchy::Rect{4, 2, 30, 18}, 20.0, fill)); }},
      {"arbitrary rotation", [fill](patchy::Document& d) { CHECK(patchy::rotate_document_arbitrary(d, 33.0, fill)); }},
      {"perspective crop",
       [fill](patchy::Document& d) {
         CHECK(patchy::perspective_crop_document(d, {4.0, 2.0, 36.0, 4.0, 33.0, 21.0, 6.0, 19.0}, 32, 18, fill));
       }},
      {"parallelogram crop",
       [fill](patchy::Document& d) {
         CHECK(patchy::perspective_crop_document(d, {4.0, 2.0, 34.0, 2.0, 38.0, 20.0, 8.0, 20.0}, 30, 18, fill));
       }},
      {"image size", [](patchy::Document& d) { patchy::resize_image_and_layers(d, 60, 48); }},
      {"canvas size",
       [](patchy::Document& d) { patchy::resize_canvas_and_layers(d, 52, 30, patchy::CanvasAnchor::BottomRight); }},
      {"canvas size, keeping the pixels",
       [fill](patchy::Document& d) {
         patchy::resize_canvas_and_layers(d, 28, 16, patchy::CanvasAnchor::Center, fill, false);
       }},
  };
}

void folder_masks_follow_whole_image_changes() {
  for (const bool deep : {false, true}) {
    for (const auto& operation : folder_mask_operations()) {
      auto document = masked_folder_document(false);
      if (deep) {
        patchy::convert_document_depth(document, patchy::BitDepth::UInt16);
      }
      operation.run(document);
      const auto& result = std::as_const(document);
      const bool outer_ok = same_mask(patchy::test::require_layer_named(result, "Outer"),
                                      patchy::test::require_layer_named(result, "Outer Twin"));
      const bool inner_ok = same_mask(patchy::test::require_layer_named(result, "Inner"),
                                      patchy::test::require_layer_named(result, "Inner Twin"));
      if (!outer_ok || !inner_ok) {
        std::cout << "  folder mask left behind: " << operation.name << (deep ? " (16-bit)" : "") << '\n';
      }
      CHECK(outer_ok);
      CHECK(inner_ok);
    }
  }
  // The placement itself, not only the twin's: a clockwise turn takes (x, y) to (H - y, x).
  auto turned = masked_folder_document(false);
  patchy::rotate_document_clockwise(turned);
  CHECK((patchy::test::require_layer_named(turned, "Outer").mask()->bounds == patchy::Rect{24 - 3 - 14, 5, 14, 20}));
  CHECK((patchy::test::require_layer_named(turned, "Inner").mask()->bounds == patchy::Rect{24 - 9 - 5, 18, 5, 7}));
  auto half = masked_folder_document(false);
  patchy::rotate_document_180(half);
  CHECK((patchy::test::require_layer_named(half, "Outer").mask()->bounds ==
         patchy::Rect{40 - 5 - 20, 24 - 3 - 14, 20, 14}));
}

void folder_vector_masks_follow_whole_image_changes() {
  for (const auto& operation : folder_mask_operations()) {
    auto document = masked_folder_document(true);
    operation.run(document);
    const auto& result = std::as_const(document);
    const bool outer_ok = same_vector_mask(patchy::test::require_layer_named(result, "Outer"),
                                           patchy::test::require_layer_named(result, "Outer Twin"));
    const bool inner_ok = same_vector_mask(patchy::test::require_layer_named(result, "Inner"),
                                           patchy::test::require_layer_named(result, "Inner Twin"));
    if (!outer_ok || !inner_ok) {
      std::cout << "  folder vector mask left behind: " << operation.name << '\n';
    }
    CHECK(outer_ok);
    CHECK(inner_ok);
  }
}

// The picture turns as one: flattening after the turn or flip equals turning the flattened image.
void folder_masks_turn_with_the_rendered_picture() {
  const patchy::Compositor compositor;
  const auto before = compositor.flatten_rgb8(masked_folder_document(true));
  const auto expect = [&](const char* name, auto&& run, std::int32_t width, std::int32_t height, auto&& source_of) {
    auto document = masked_folder_document(true);
    run(document);
    const auto after = compositor.flatten_rgb8(document);
    CHECK(after.width() == width && after.height() == height);
    int wrong = 0;
    for (std::int32_t y = 0; y < height; ++y) {
      for (std::int32_t x = 0; x < width; ++x) {
        const auto [from_x, from_y] = source_of(x, y);
        const auto* a = after.pixel(x, y);
        const auto* b = before.pixel(from_x, from_y);
        wrong += std::equal(a, a + 3, b) ? 0 : 1;
      }
    }
    if (wrong != 0) {
      std::cout << "  " << name << ": " << wrong << " pixels differ\n";
    }
    CHECK(wrong == 0);
  };
  using Point = std::pair<std::int32_t, std::int32_t>;
  expect("clockwise", [](auto& d) { patchy::rotate_document_clockwise(d); }, 24, 40,
         [](std::int32_t x, std::int32_t y) { return Point{y, 23 - x}; });
  expect("counterclockwise", [](auto& d) { patchy::rotate_document_counterclockwise(d); }, 24, 40,
         [](std::int32_t x, std::int32_t y) { return Point{39 - y, x}; });
  expect("180", [](auto& d) { patchy::rotate_document_180(d); }, 40, 24,
         [](std::int32_t x, std::int32_t y) { return Point{39 - x, 23 - y}; });
  expect("horizontal", [](auto& d) { patchy::flip_document_horizontal(d); }, 40, 24,
         [](std::int32_t x, std::int32_t y) { return Point{39 - x, y}; });
  expect("vertical", [](auto& d) { patchy::flip_document_vertical(d); }, 40, 24,
         [](std::int32_t x, std::int32_t y) { return Point{x, 23 - y}; });
  expect("crop", [](auto& d) { CHECK(patchy::crop_document(d, patchy::Rect{7, 4, 20, 12})); }, 20, 12,
         [](std::int32_t x, std::int32_t y) { return Point{x + 7, y + 4}; });
}

void document_rotate_counterclockwise_changes_canvas_and_writes_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(40, 180, 255);
  CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{0, 0, 8, 6}, options).empty());
  patchy::rotate_document_counterclockwise(document);
  CHECK(document.width() == 48);
  CHECK(document.height() == 64);
  CHECK(document.find_layer(layer_id)->pixels().pixel(0, 63)[3] == 255);
  CHECK(document.find_layer(layer_id)->pixels().pixel(47, 0)[3] == 0);
  write_bmp_artifact("document_rotate_counterclockwise", document);
}

void document_wrap_offset_rolls_content_and_inverts_exactly() {
  // Odd dimensions on purpose: the seam toggle applies the exact stored inverse, so
  // (dx, dy) followed by (-dx, -dy) must restore byte-identical pixels even when
  // width / 2 twice does not add up to width.
  patchy::Document document(7, 5, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(7, 5, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 5; ++y) {
    for (std::int32_t x = 0; x < 7; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(10 + x * 30);
      px[1] = static_cast<std::uint8_t>(20 + y * 40);
      px[2] = static_cast<std::uint8_t>(x * 5 + y);
      px[3] = 255;
    }
  }
  auto& layer = document.add_pixel_layer("Art", std::move(pixels));
  const auto layer_id = layer.id();
  // A positioned mask smaller than the canvas: the roll must expand it to the canvas
  // plane (default color where it did not reach) and wrap it with the content.
  patchy::LayerMask mask;
  mask.bounds = patchy::Rect{1, 1, 3, 2};
  mask.pixels = patchy::PixelBuffer(3, 2, patchy::PixelFormat::gray8());
  mask.pixels.clear(40);
  mask.default_color = 255;
  layer.set_mask(mask);
  patchy::DocumentChannel channel(1, "Extra", patchy::DocumentChannelKind::Alpha,
                                  patchy::PixelBuffer(7, 5, patchy::PixelFormat::gray8()));
  for (std::int32_t y = 0; y < 5; ++y) {
    for (std::int32_t x = 0; x < 7; ++x) {
      *channel.pixels().pixel(x, y) = static_cast<std::uint8_t>(x + y * 7);
    }
  }
  document.add_channel(std::move(channel));

  patchy::wrap_offset_document(document, 3, 2);
  const auto* rolled = document.find_layer(layer_id);
  CHECK(rolled != nullptr);
  CHECK(rolled->bounds().x == 0 && rolled->bounds().y == 0);
  CHECK(rolled->bounds().width == 7 && rolled->bounds().height == 5);
  for (std::int32_t y = 0; y < 5; ++y) {
    for (std::int32_t x = 0; x < 7; ++x) {
      const auto* px = rolled->pixels().pixel((x + 3) % 7, (y + 2) % 5);
      CHECK(px[0] == 10 + x * 30);
      CHECK(px[1] == 20 + y * 40);
      CHECK(px[2] == x * 5 + y);
    }
  }
  CHECK(rolled->mask().has_value());
  CHECK(rolled->mask()->bounds.width == 7 && rolled->mask()->bounds.height == 5);
  // Mask value stored at (1,1)-(3,2) rolls to (+3,+2); everywhere else default 255.
  CHECK(*rolled->mask()->pixels.pixel(4, 3) == 40);
  CHECK(*rolled->mask()->pixels.pixel(6, 4) == 40);
  CHECK(*rolled->mask()->pixels.pixel(0, 0) == 255);
  CHECK(*rolled->mask()->pixels.pixel(1, 1) == 255);
  CHECK(*document.channels().front().pixels().pixel(3, 2) == 0);
  CHECK(*document.channels().front().pixels().pixel(2, 1) == 6 + 4 * 7);

  patchy::wrap_offset_document(document, -3, -2);
  const auto* restored = document.find_layer(layer_id);
  for (std::int32_t y = 0; y < 5; ++y) {
    for (std::int32_t x = 0; x < 7; ++x) {
      const auto* px = restored->pixels().pixel(x, y);
      CHECK(px[0] == 10 + x * 30);
      CHECK(px[1] == 20 + y * 40);
      CHECK(px[2] == x * 5 + y);
      CHECK(px[3] == 255);
    }
  }
  CHECK(*restored->mask()->pixels.pixel(1, 1) == 40);
  CHECK(*restored->mask()->pixels.pixel(3, 2) == 40);
  CHECK(*restored->mask()->pixels.pixel(0, 0) == 255);
  CHECK(*restored->mask()->pixels.pixel(4, 1) == 255);
  CHECK(*document.channels().front().pixels().pixel(0, 0) == 0);
  CHECK(*document.channels().front().pixels().pixel(6, 4) == 6 + 4 * 7);
}

void tool_stroke_selection_draws_border_and_writes_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(20, 20, 20);
  options.brush_size = 3;
  options.selection = patchy::Rect{14, 10, 30, 22};
  const auto dirty = patchy::draw_rectangle(document, layer_id, *options.selection, options, false);
  CHECK(!dirty.empty());
  CHECK(document.find_layer(layer_id)->pixels().pixel(14, 10)[3] == 255);
  CHECK(document.find_layer(layer_id)->pixels().pixel(20, 16)[3] == 0);
  write_bmp_artifact("tool_stroke_selection", document);
}

void layer_merge_visible_creates_flattened_artifact() {
  auto document = make_tool_document();
  const auto layer_id = active_tool_layer(document);
  auto options = tool_options(0, 120, 255);
  CHECK(!patchy::fill_rect(document, layer_id, patchy::Rect{4, 4, 24, 18}, options).empty());
  auto merged_pixels = patchy::Compositor{}.flatten_rgb8(document);
  document.add_pixel_layer("Merged Visible", std::move(merged_pixels));
  CHECK(document.layers().size() == 3);
  CHECK(document.layers().back().pixels().format() == patchy::PixelFormat::rgb8());
  CHECK(document.layers().back().pixels().pixel(5, 5)[2] == 255);
  write_bmp_artifact("layer_merge_visible", document);
}

void filters_register_and_apply() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  CHECK(registry.find("patchy.filters.invert") != nullptr);
  CHECK(registry.find("patchy.filters.brightness_contrast") != nullptr);
  CHECK(registry.find("patchy.filters.brightness_plus") == nullptr);
  CHECK(registry.find("patchy.filters.contrast_plus") == nullptr);
  CHECK(registry.find("patchy.filters.grayscale") != nullptr);
  CHECK(registry.find("patchy.filters.desaturate") != nullptr);
  CHECK(registry.find("patchy.filters.auto_tone") != nullptr);
  CHECK(registry.find("patchy.filters.auto_contrast") != nullptr);
  CHECK(registry.find("patchy.filters.auto_color") != nullptr);
  CHECK(registry.find("patchy.filters.soft_glow") != nullptr);
  CHECK(registry.find("patchy.filters.punchy_color") != nullptr);
  CHECK(registry.find("patchy.filters.noir") != nullptr);
  CHECK(registry.find("patchy.filters.cinematic_matte") != nullptr);
  CHECK(registry.find("patchy.filters.vintage_fade") != nullptr);
  CHECK(registry.find("patchy.filters.sepia") != nullptr);
  CHECK(registry.find("patchy.filters.threshold") != nullptr);
  CHECK(registry.find("patchy.filters.posterize") != nullptr);
  CHECK(registry.find("patchy.filters.box_blur") != nullptr);
  CHECK(registry.find("patchy.filters.sharpen") != nullptr);
  CHECK(registry.find("patchy.filters.unsharp_mask") != nullptr);
  CHECK(registry.find("patchy.filters.gaussian_blur") != nullptr);
  CHECK(registry.find("patchy.filters.motion_blur") != nullptr);
  CHECK(registry.find("patchy.filters.radial_blur") != nullptr);
  CHECK(registry.find("patchy.filters.edge_detect") != nullptr);
  CHECK(registry.find("patchy.filters.emboss") != nullptr);
  CHECK(registry.find("patchy.filters.glowing_edges") != nullptr);
  CHECK(registry.find("patchy.filters.twirl") != nullptr);
  CHECK(registry.find("patchy.filters.wave") != nullptr);
  CHECK(registry.find("patchy.filters.pinch_bloat") != nullptr);
  CHECK(registry.find("patchy.filters.clouds") != nullptr);
  CHECK(registry.find("patchy.filters.pixelate") != nullptr);
  CHECK(registry.find("patchy.filters.color_halftone") != nullptr);
  CHECK(registry.find("patchy.filters.film_grain") != nullptr);
  CHECK(registry.find("patchy.filters.vignette") != nullptr);
  CHECK(registry.find("patchy.filters.lens_blur") != nullptr);
  CHECK(registry.find("patchy.filters.iris_blur") != nullptr);
  CHECK(registry.find("patchy.filters.plastic_wrap") != nullptr);
  CHECK(registry.find("patchy.filters.add_noise") != nullptr);

  auto pixels = solid_rgb(1, 1, 1, 2, 3);
  registry.apply("patchy.filters.invert", pixels);
  const auto* px = pixels.pixel(0, 0);
  CHECK(px[0] == 254);
  CHECK(px[1] == 253);
  CHECK(px[2] == 252);
}

void filters_builtin_effects_apply_and_write_artifacts() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  const std::vector<std::pair<std::string, std::string>> filters = {
      {"patchy.filters.brightness_contrast", "filter_brightness_contrast"},
      {"patchy.filters.grayscale", "filter_grayscale"},
      {"patchy.filters.desaturate", "filter_desaturate"},
      {"patchy.filters.auto_tone", "filter_auto_tone"},
      {"patchy.filters.auto_contrast", "filter_auto_contrast"},
      {"patchy.filters.auto_color", "filter_auto_color"},
      {"patchy.filters.soft_glow", "filter_soft_glow"},
      {"patchy.filters.punchy_color", "filter_punchy_color"},
      {"patchy.filters.noir", "filter_noir"},
      {"patchy.filters.cinematic_matte", "filter_cinematic_matte"},
      {"patchy.filters.vintage_fade", "filter_vintage_fade"},
      {"patchy.filters.sepia", "filter_sepia"},
      {"patchy.filters.threshold", "filter_threshold"},
      {"patchy.filters.posterize", "filter_posterize"},
      {"patchy.filters.box_blur", "filter_box_blur"},
      {"patchy.filters.sharpen", "filter_sharpen"},
      {"patchy.filters.unsharp_mask", "filter_unsharp_mask"},
      {"patchy.filters.gaussian_blur", "filter_gaussian_blur"},
      {"patchy.filters.motion_blur", "filter_motion_blur"},
      {"patchy.filters.radial_blur", "filter_radial_blur"},
      {"patchy.filters.edge_detect", "filter_edge_detect"},
      {"patchy.filters.emboss", "filter_emboss"},
      {"patchy.filters.glowing_edges", "filter_glowing_edges"},
      {"patchy.filters.twirl", "filter_twirl"},
      {"patchy.filters.wave", "filter_wave"},
      {"patchy.filters.pinch_bloat", "filter_pinch_bloat"},
      {"patchy.filters.clouds", "filter_clouds"},
      {"patchy.filters.pixelate", "filter_pixelate"},
      {"patchy.filters.color_halftone", "filter_color_halftone"},
      {"patchy.filters.film_grain", "filter_film_grain"},
      {"patchy.filters.vignette", "filter_vignette"},
      {"patchy.filters.lens_blur", "filter_lens_blur"},
      {"patchy.filters.iris_blur", "filter_iris_blur"},
      {"patchy.filters.plastic_wrap", "filter_plastic_wrap"},
  };

  for (const auto& [identifier, artifact_name] : filters) {
    auto document = make_filter_document();
    auto& pixels = document.layers().front().pixels();
    registry.apply(identifier, pixels);
    CHECK(!pixels.empty());
    write_bmp_artifact(artifact_name, document);
  }

  auto brightness_contrast = make_filter_document();
  const auto* original_brightness_contrast_px = brightness_contrast.layers().front().pixels().pixel(0, 0);
  const auto original_brightness_contrast_red = original_brightness_contrast_px[0];
  const auto original_brightness_contrast_green = original_brightness_contrast_px[1];
  const auto original_brightness_contrast_blue = original_brightness_contrast_px[2];
  registry.apply("patchy.filters.brightness_contrast", brightness_contrast.layers().front().pixels());
  const auto* brightness_contrast_px = brightness_contrast.layers().front().pixels().pixel(0, 0);
  CHECK(brightness_contrast_px[0] == original_brightness_contrast_red);
  CHECK(brightness_contrast_px[1] == original_brightness_contrast_green);
  CHECK(brightness_contrast_px[2] == original_brightness_contrast_blue);

  auto threshold = make_filter_document();
  registry.apply("patchy.filters.threshold", threshold.layers().front().pixels());
  const auto* threshold_px = threshold.layers().front().pixels().pixel(0, 0);
  CHECK(threshold_px[0] == 0);
  CHECK(threshold_px[1] == 0);
  CHECK(threshold_px[2] == 0);

  auto desaturate = make_filter_document();
  registry.apply("patchy.filters.desaturate", desaturate.layers().front().pixels());
  const auto* desaturated_px = desaturate.layers().front().pixels().pixel(3, 2);
  CHECK(desaturated_px[0] == desaturated_px[1]);
  CHECK(desaturated_px[1] == desaturated_px[2]);

  // Auto Contrast is composite: the fixture's merged histogram has 2304
  // samples (0.1% threshold 2), trips at 0 (the R=0 column plus the G=0 row)
  // and at 248 (the R maximum), so every channel maps through
  // lround(float(v * 255 / 248.0)) and the fixture's blue cast survives:
  // (0,0) (0,0,80) -> (0,0,82) and (31,23) (248,230,134) -> (255,236,138).
  auto auto_contrast = make_filter_document();
  registry.apply("patchy.filters.auto_contrast", auto_contrast.layers().front().pixels());
  const auto* low_px = auto_contrast.layers().front().pixels().pixel(0, 0);
  const auto* high_px = auto_contrast.layers().front().pixels().pixel(31, 23);
  CHECK(low_px[0] == 0);
  CHECK(low_px[1] == 0);
  CHECK(low_px[2] == 82);
  CHECK(high_px[0] == 255);
  CHECK(high_px[1] == 236);
  CHECK(high_px[2] == 138);

  // Auto Tone stretches each channel independently: R clips to {0,248},
  // G to {0,230}, and B to {81,133} (the single-count 80 and 134 corners sit
  // under the threshold of 1), so both fixture corners reach full black and
  // full white.
  auto auto_tone = make_filter_document();
  registry.apply("patchy.filters.auto_tone", auto_tone.layers().front().pixels());
  const auto* tone_low_px = auto_tone.layers().front().pixels().pixel(0, 0);
  const auto* tone_high_px = auto_tone.layers().front().pixels().pixel(31, 23);
  CHECK(tone_low_px[0] == 0);
  CHECK(tone_low_px[1] == 0);
  CHECK(tone_low_px[2] == 0);
  CHECK(tone_high_px[0] == 255);
  CHECK(tone_high_px[1] == 255);
  CHECK(tone_high_px[2] == 255);

  // A neutral image gives Auto Color no cast to remove, so it stretches exactly as Auto
  // Tone does: 180 pixels of 40, 60 of 200 and 16 of 80 map 80 to 64. (Before the
  // Photoshop calibration a gamma pushed the mean, 80, up to 128.)
  auto skewed_tone = patchy::PixelBuffer(16, 16, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < 16; ++x) {
      const auto index = y * 16 + x;
      const auto value = static_cast<std::uint8_t>(index < 180 ? 40 : index < 240 ? 200 : 80);
      auto* px = skewed_tone.pixel(x, y);
      px[0] = px[1] = px[2] = value;
    }
  }
  auto skewed_color = skewed_tone;
  registry.apply("patchy.filters.auto_tone", skewed_tone);
  registry.apply("patchy.filters.auto_color", skewed_color);
  CHECK(skewed_tone.pixel(0, 0)[0] == 0);
  CHECK(skewed_color.pixel(0, 0)[0] == 0);
  CHECK(skewed_tone.pixel(8, 12)[0] == 255);
  CHECK(skewed_color.pixel(8, 12)[0] == 255);
  CHECK(skewed_tone.pixel(10, 15)[0] == 64);
  CHECK(skewed_color.pixel(10, 15)[0] == 64);

  auto noir = make_filter_document();
  registry.apply("patchy.filters.noir", noir.layers().front().pixels());
  const auto* noir_px = noir.layers().front().pixels().pixel(10, 10);
  CHECK(noir_px[0] == noir_px[1]);
  CHECK(noir_px[1] == noir_px[2]);

  auto pin_blur = patchy::PixelBuffer(5, 5, patchy::PixelFormat::rgb8());
  pin_blur.pixel(2, 2)[0] = 255;
  pin_blur.pixel(2, 2)[1] = 255;
  pin_blur.pixel(2, 2)[2] = 255;
  registry.apply("patchy.filters.gaussian_blur", pin_blur);
  CHECK(pin_blur.pixel(2, 2)[0] > pin_blur.pixel(1, 2)[0]);
  CHECK(pin_blur.pixel(1, 2)[0] > 0);
  CHECK(pin_blur.pixel(2, 2)[0] < 255);

  auto unsharp = solid_rgb(5, 1, 40, 40, 40);
  for (std::int32_t x = 2; x < unsharp.width(); ++x) {
    auto* px = unsharp.pixel(x, 0);
    px[0] = 160;
    px[1] = 160;
    px[2] = 160;
  }
  registry.apply("patchy.filters.unsharp_mask", unsharp);
  CHECK(unsharp.pixel(1, 0)[0] < 40);
  CHECK(unsharp.pixel(2, 0)[0] > 160);

  auto motion = solid_rgb(31, 1, 0, 0, 0);
  motion.pixel(15, 0)[0] = 255;
  motion.pixel(15, 0)[1] = 255;
  motion.pixel(15, 0)[2] = 255;
  registry.apply("patchy.filters.motion_blur", motion);
  CHECK(motion.pixel(15, 0)[0] < 255);
  CHECK(motion.pixel(4, 0)[0] > 0);
  CHECK(motion.pixel(26, 0)[0] > 0);

  const auto make_transparent_red_stroke = [] {
    auto pixels = solid_rgba(65, 65, 0, 0, 0, 0);
    for (std::int32_t y = 10; y <= 54; ++y) {
      for (std::int32_t x = 43; x <= 45; ++x) {
        auto* px = pixels.pixel(x, y);
        px[0] = 230;
        px[1] = 20;
        px[2] = 20;
        px[3] = 255;
      }
    }
    for (std::int32_t i = 0; i < 30; ++i) {
      auto* px = pixels.pixel(16 + i, 42 - i / 2);
      px[0] = 230;
      px[1] = 20;
      px[2] = 20;
      px[3] = 255;
    }
    return pixels;
  };
  const auto check_transparent_spatial_filter = [&](std::string_view identifier) {
    const auto before = make_transparent_red_stroke();
    auto after = before;
    registry.apply(identifier, after);
    int spread_pixels = 0;
    bool kept_clean_red = false;
    for (std::int32_t y = 0; y < after.height(); ++y) {
      for (std::int32_t x = 0; x < after.width(); ++x) {
        const auto* src = before.pixel(x, y);
        const auto* dst = after.pixel(x, y);
        if (src[3] == 0 && dst[3] > 8) {
          ++spread_pixels;
          kept_clean_red = kept_clean_red || (dst[0] > 180 && dst[1] < 80 && dst[2] < 80);
        }
      }
    }
    CHECK(spread_pixels > 0);
    CHECK(kept_clean_red);
  };
  check_transparent_spatial_filter("patchy.filters.box_blur");
  check_transparent_spatial_filter("patchy.filters.gaussian_blur");
  check_transparent_spatial_filter("patchy.filters.motion_blur");
  check_transparent_spatial_filter("patchy.filters.radial_blur");
  check_transparent_spatial_filter("patchy.filters.pixelate");
  auto transparent_clouds = solid_rgba(16, 16, 0, 0, 0, 0);
  registry.apply("patchy.filters.clouds", transparent_clouds);
  CHECK(transparent_clouds.pixel(0, 0)[3] == 255);
  CHECK(transparent_clouds.pixel(15, 15)[3] == 255);

  auto edge = solid_rgb(3, 3, 0, 0, 0);
  for (std::int32_t y = 0; y < edge.height(); ++y) {
    for (std::int32_t x = 1; x < edge.width(); ++x) {
      auto* px = edge.pixel(x, y);
      px[0] = 255;
      px[1] = 255;
      px[2] = 255;
    }
  }
  registry.apply("patchy.filters.edge_detect", edge);
  CHECK(edge.pixel(1, 1)[0] == 255);
  CHECK(edge.pixel(1, 1)[1] == 255);
  CHECK(edge.pixel(1, 1)[2] == 255);

  auto glowing = solid_rgb(3, 3, 0, 0, 0);
  for (std::int32_t y = 0; y < glowing.height(); ++y) {
    for (std::int32_t x = 1; x < glowing.width(); ++x) {
      auto* px = glowing.pixel(x, y);
      px[0] = 255;
      px[1] = 255;
      px[2] = 255;
    }
  }
  registry.apply("patchy.filters.glowing_edges", glowing);
  CHECK(glowing.pixel(1, 1)[0] > 0);
  CHECK(glowing.pixel(0, 1)[0] < glowing.pixel(1, 1)[0]);

  auto relief = solid_rgb(3, 3, 100, 110, 120);
  registry.apply("patchy.filters.emboss", relief);
  CHECK(relief.pixel(1, 1)[0] == 128);
  CHECK(relief.pixel(1, 1)[1] == 128);
  CHECK(relief.pixel(1, 1)[2] == 128);

  auto twirled = make_filter_document();
  const auto twirl_before = twirled.layers().front().pixels();
  registry.apply("patchy.filters.twirl", twirled.layers().front().pixels());
  const auto twirl_after_data = twirled.layers().front().pixels().data();
  const auto twirl_before_data = twirl_before.data();
  CHECK(!std::equal(twirl_after_data.begin(), twirl_after_data.end(), twirl_before_data.begin()));

  auto wave = patchy::PixelBuffer(64, 16, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < wave.height(); ++y) {
    for (std::int32_t x = 0; x < wave.width(); ++x) {
      auto* px = wave.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(x * 3);
      px[1] = 0;
      px[2] = 0;
    }
  }
  const auto wave_before = wave.pixel(10, 12)[0];
  registry.apply("patchy.filters.wave", wave);
  CHECK(wave.pixel(10, 12)[0] > wave_before);

  auto pinch = patchy::PixelBuffer(33, 33, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < pinch.height(); ++y) {
    for (std::int32_t x = 0; x < pinch.width(); ++x) {
      auto* px = pinch.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(x * 6);
      px[1] = 0;
      px[2] = 0;
    }
  }
  const auto pinch_before = pinch.pixel(20, 16)[0];
  registry.apply("patchy.filters.pinch_bloat", pinch);
  CHECK(pinch.pixel(20, 16)[0] < pinch_before);

  auto clouds = make_filter_document();
  registry.apply("patchy.filters.clouds", clouds.layers().front().pixels());
  const auto* cloud_a = clouds.layers().front().pixels().pixel(0, 0);
  const auto* cloud_b = clouds.layers().front().pixels().pixel(31, 23);
  CHECK(cloud_a[0] == cloud_a[1]);
  CHECK(cloud_a[1] == cloud_a[2]);
  CHECK(cloud_a[0] != cloud_b[0]);

  auto pixelated = make_filter_document();
  registry.apply("patchy.filters.pixelate", pixelated.layers().front().pixels());
  const auto* pixelated_px = pixelated.layers().front().pixels().pixel(0, 0);
  CHECK(pixelated_px[0] == 12);
  CHECK(pixelated_px[1] == 15);
  CHECK(pixelated_px[2] == 83);

  auto halftone = solid_rgb(24, 24, 128, 128, 128);
  registry.apply("patchy.filters.color_halftone", halftone);
  bool halftone_varied = false;
  const auto* halftone_first = halftone.pixel(0, 0);
  for (std::int32_t y = 0; y < halftone.height(); ++y) {
    for (std::int32_t x = 0; x < halftone.width(); ++x) {
      const auto* px = halftone.pixel(x, y);
      halftone_varied = halftone_varied || px[0] != halftone_first[0] || px[1] != halftone_first[1] ||
                        px[2] != halftone_first[2];
    }
  }
  CHECK(halftone_varied);

  auto grain_a = solid_rgb(2, 2, 128, 128, 128);
  auto grain_b = solid_rgb(2, 2, 128, 128, 128);
  registry.apply("patchy.filters.film_grain", grain_a);
  registry.apply("patchy.filters.film_grain", grain_b);
  bool grain_changed = false;
  for (std::int32_t y = 0; y < grain_a.height(); ++y) {
    for (std::int32_t x = 0; x < grain_a.width(); ++x) {
      const auto* a = grain_a.pixel(x, y);
      const auto* b = grain_b.pixel(x, y);
      for (std::uint16_t channel = 0; channel < 3; ++channel) {
        CHECK(a[channel] == b[channel]);
        grain_changed = grain_changed || a[channel] != 128;
      }
    }
  }
  CHECK(grain_changed);

  auto vignetted = solid_rgb(5, 5, 255, 255, 255);
  registry.apply("patchy.filters.vignette", vignetted);
  CHECK(vignetted.pixel(2, 2)[0] == 255);
  CHECK(vignetted.pixel(0, 0)[0] < 130);
}

void filter_catalog_defines_stable_named_contracts() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  using Category = patchy::FilterCategory;
  struct ExpectedFilter {
    const char* identifier;
    Category category;
    bool adjustment_only;
    std::vector<std::pair<const char*, std::int64_t>> defaults;
  };
  const std::vector<ExpectedFilter> expected = {
      {"patchy.filters.invert", Category::Adjustment, true, {{"amount", 100}}},
      {"patchy.filters.brightness_contrast", Category::Adjustment, true,
       {{"brightness", 0}, {"contrast", 0}}},
      {"patchy.filters.grayscale", Category::Adjustment, true, {{"amount", 100}}},
      {"patchy.filters.desaturate", Category::Adjustment, true, {{"amount", 100}}},
      {"patchy.filters.auto_tone", Category::Adjustment, true, {{"amount", 100}}},
      {"patchy.filters.auto_contrast", Category::Adjustment, true, {{"amount", 100}}},
      {"patchy.filters.auto_color", Category::Adjustment, true, {{"amount", 100}}},
      {"patchy.filters.soft_glow", Category::PhotoLooks, false, {{"amount", 100}}},
      {"patchy.filters.punchy_color", Category::PhotoLooks, false, {{"amount", 100}}},
      {"patchy.filters.noir", Category::PhotoLooks, false, {{"amount", 100}}},
      {"patchy.filters.cinematic_matte", Category::PhotoLooks, false, {{"amount", 100}}},
      {"patchy.filters.vintage_fade", Category::PhotoLooks, false, {{"amount", 100}}},
      {"patchy.filters.sepia", Category::PhotoLooks, false, {{"amount", 100}}},
      {"patchy.filters.threshold", Category::Adjustment, true, {{"threshold", 128}}},
      {"patchy.filters.posterize", Category::Adjustment, true, {{"levels", 4}}},
      {"patchy.filters.box_blur", Category::Blur, false, {{"radius", 1}}},
      {"patchy.filters.sharpen", Category::Sharpen, false, {{"amount", 100}}},
      {"patchy.filters.unsharp_mask", Category::Sharpen, false,
       {{"amount", 150}, {"radius", 2}, {"threshold", 8}}},
      {"patchy.filters.gaussian_blur", Category::Blur, false, {{"radius", 2}}},
      {"patchy.filters.motion_blur", Category::Blur, false, {{"angle", 0}, {"distance", 12}}},
      {"patchy.filters.radial_blur", Category::Blur, false, {{"amount", 35}, {"samples", 16}}},
      {"patchy.filters.edge_detect", Category::Stylize, false, {{"strength", 100}}},
      {"patchy.filters.emboss", Category::Stylize, false,
       {{"angle", 135}, {"height", 2}, {"amount", 100}}},
      {"patchy.filters.glowing_edges", Category::Stylize, false,
       {{"edge_width", 2}, {"brightness", 140}, {"smoothness", 2}}},
      {"patchy.filters.twirl", Category::Distort, false, {{"angle", 180}, {"radius", 100}}},
      {"patchy.filters.wave", Category::Distort, false,
       {{"amplitude", 12}, {"wavelength", 48}, {"phase", 0}}},
      {"patchy.filters.pinch_bloat", Category::Distort, false,
       {{"amount", 35}, {"radius", 100}}},
      {"patchy.filters.clouds", Category::Render, false,
       {{"scale", 96}, {"detail", 6}, {"contrast", 40}, {"seed", 1}}},
      {"patchy.filters.pixelate", Category::Pixelate, false, {{"block_size", 4}}},
      {"patchy.filters.color_halftone", Category::Pixelate, false,
       {{"cell_size", 10}, {"intensity", 75}, {"contrast", 60}}},
      {"patchy.filters.film_grain", Category::Noise, false, {{"amount", 50}}},
      {"patchy.filters.add_noise", Category::Noise, false, {{"seed", 1}}},
      {"patchy.filters.vignette", Category::PhotoLooks, false, {{"strength", 55}}},
      {"patchy.filters.high_pass", Category::Sharpen, false, {{"radius", 10}}},
      {"patchy.filters.median", Category::Noise, false, {{"radius", 1}}},
      {"patchy.filters.dust_and_scratches", Category::Noise, false,
       {{"radius", 1}, {"threshold", 0}}},
      {"patchy.filters.surface_blur", Category::Blur, false,
       {{"radius", 5}, {"threshold", 15}}},
      {"patchy.filters.lens_blur", Category::Blur, false, {}},
      {"patchy.filters.iris_blur", Category::Blur, false, {}},
      {"patchy.filters.tilt_shift_blur", Category::Blur, false, {}},
      {"patchy.filters.plastic_wrap", Category::Artistic, false,
       {{"highlight_strength", 9}, {"detail", 7}, {"smoothness", 5}}},
      {"patchy.filters.blur", Category::Blur, false, {}},
      {"patchy.filters.blur_more", Category::Blur, false, {}},
      {"patchy.filters.average", Category::Blur, false, {}},
      {"patchy.filters.sharpen_more", Category::Sharpen, false, {}},
      {"patchy.filters.sharpen_edges", Category::Sharpen, false, {}},
      {"patchy.filters.diffuse", Category::Stylize, false, {}},
      {"patchy.filters.extrude", Category::Stylize, false, {}},
      {"patchy.filters.find_edges", Category::Stylize, false, {}},
      {"patchy.filters.solarize", Category::Stylize, false, {}},
      {"patchy.filters.tiles", Category::Stylize, false, {}},
      {"patchy.filters.trace_contour", Category::Stylize, false, {}},
      {"patchy.filters.wind", Category::Stylize, false, {}},
      {"patchy.filters.difference_clouds", Category::Render, false, {}},
      {"patchy.filters.fibers", Category::Render, false, {}},
      {"patchy.filters.flame", Category::Render, false, {}},
      {"patchy.filters.lens_flare", Category::Render, false, {}},
  };
  // GitHub issue 496: parameter keys in order and the pixel-distance ones.
  const std::vector<std::pair<std::string_view, std::vector<std::string_view>>>
      issue_496_parameters = {
          {"patchy.filters.diffuse", {"mode"}},
          {"patchy.filters.extrude",
           {"type", "size", "depth", "heights", "solid_front", "seed"}},
          {"patchy.filters.find_edges", {}},
          {"patchy.filters.solarize", {}},
          {"patchy.filters.tiles", {"count", "max_offset", "fill", "seed"}},
          {"patchy.filters.trace_contour", {"level", "edge"}},
          {"patchy.filters.wind", {"method", "direction", "angle", "length"}},
          {"patchy.filters.difference_clouds",
           {"scale", "detail", "contrast", "seed"}},
          {"patchy.filters.fibers", {"variance", "strength"}},
          {"patchy.filters.flame",
           {"colors", "mode", "rise", "length", "width", "turbulence",
            "flicker", "density", "lean", "core", "glow", "smoke", "sparks",
            "opacity", "seed", "center_x", "center_y"}},
          {"patchy.filters.lens_flare",
           {"lens", "brightness", "center_x", "center_y"}},
      };

  const auto has_center_parameters = [](std::string_view identifier) {
    return identifier == "patchy.filters.radial_blur" ||
           identifier == "patchy.filters.twirl" ||
           identifier == "patchy.filters.pinch_bloat" ||
           identifier == "patchy.filters.vignette";
  };
  const auto expected_presentation = [](std::string_view identifier,
                                        std::string_view key) {
    using Presentation = patchy::FilterParameterPresentation;
    if (key == "center_x") {
      return Presentation::CenterXPercent;
    }
    if (key == "seed") {
      return Presentation::RandomSeed;
    }
    if (key == "center_y") {
      return Presentation::CenterYPercent;
    }
    if (key == "angle" &&
        (identifier == "patchy.filters.motion_blur" ||
         identifier == "patchy.filters.emboss" ||
         identifier == "patchy.filters.twirl")) {
      return Presentation::Angle;
    }
    if (key == "radius" &&
        (identifier == "patchy.filters.twirl" ||
         identifier == "patchy.filters.pinch_bloat")) {
      return Presentation::EffectRadiusPercent;
    }
    if (identifier == "patchy.filters.wave") {
      if (key == "amplitude") {
        return Presentation::WaveAmplitude;
      }
      if (key == "wavelength") {
        return Presentation::WaveWavelength;
      }
      if (key == "phase") {
        return Presentation::WavePhase;
      }
    }
    return Presentation::Standard;
  };

  CHECK(registry.filters().size() == expected.size());
  std::unordered_set<std::string> spatial_parameters;
  for (std::size_t filter_index = 0; filter_index < expected.size(); ++filter_index) {
    const auto& actual = registry.filters()[filter_index];
    const auto& wanted = expected[filter_index];
    CHECK(actual.identifier == wanted.identifier);
    CHECK(actual.catalog.category == wanted.category);
    CHECK(actual.catalog.adjustment_only == wanted.adjustment_only);
    CHECK(actual.catalog.schema_version == 1);
    CHECK(static_cast<bool>(actual.catalog.execute));
    if (const auto issue_496 = std::find_if(
            issue_496_parameters.begin(), issue_496_parameters.end(),
            [&](const auto& entry) { return entry.first == actual.identifier; });
        issue_496 != issue_496_parameters.end()) {
      const auto invocation = registry.default_invocation(actual.identifier);
      CHECK(actual.catalog.parameters.size() == issue_496->second.size());
      CHECK(invocation.parameters.size() == issue_496->second.size());
      for (std::size_t index = 0;
           index < std::min(actual.catalog.parameters.size(), issue_496->second.size());
           ++index) {
        const auto& parameter = actual.catalog.parameters[index];
        CHECK(parameter.key == issue_496->second[index]);
        CHECK(!parameter.display_name.empty());
        CHECK(!parameter.control_object_name.empty());
        CHECK(invocation.parameters.count(parameter.key) == 1U);
        if (parameter.key == "center_x" || parameter.key == "center_y") {
          CHECK(parameter.presentation ==
                expected_presentation(actual.identifier, parameter.key));
        }
        if (parameter.spatial_scale == patchy::FilterSpatialScale::Pixels) {
          spatial_parameters.insert(actual.identifier + "/" + parameter.key);
          CHECK(parameter.unit == patchy::FilterParameterUnit::Pixels);
        }
      }
      CHECK(actual.catalog.fills_entire_canvas ==
            (actual.identifier == "patchy.filters.difference_clouds" ||
             actual.identifier == "patchy.filters.fibers" ||
             actual.identifier == "patchy.filters.flame" ||
             actual.identifier == "patchy.filters.lens_flare"));
      continue;
    }
    if (actual.identifier == "patchy.filters.lens_blur") {
      using Kind = patchy::FilterParameterKind;
      using Presentation = patchy::FilterParameterPresentation;
      using Scale = patchy::FilterSpatialScale;
      using Unit = patchy::FilterParameterUnit;
      CHECK(actual.catalog.parameters.size() == 4U);
      const auto invocation = registry.default_invocation(actual.identifier);
      const auto& radius = actual.catalog.parameters[0];
      CHECK(radius.key == "radius");
      CHECK(radius.control_object_name == "filterRadius");
      CHECK(radius.kind == Kind::Double);
      CHECK(radius.minimum == 0.0 && radius.maximum == 100.0);
      CHECK(radius.step == 0.1);
      CHECK(radius.unit == Unit::Pixels);
      CHECK(radius.spatial_scale == Scale::Pixels);
      CHECK(std::get<double>(radius.default_value) == 15.0);
      CHECK(radius.practical_minimum == 0.0);
      CHECK(radius.practical_maximum == 50.0);
      const auto& blades = actual.catalog.parameters[1];
      CHECK(blades.key == "blades");
      CHECK(blades.kind == Kind::Integer);
      CHECK(blades.minimum == 3.0 && blades.maximum == 8.0);
      CHECK(std::get<std::int64_t>(blades.default_value) == 6);
      const auto& curvature = actual.catalog.parameters[2];
      CHECK(curvature.key == "blade_curvature");
      CHECK(curvature.unit == Unit::Percent);
      CHECK(std::get<std::int64_t>(curvature.default_value) == 50);
      const auto& rotation = actual.catalog.parameters[3];
      CHECK(rotation.key == "rotation");
      CHECK(rotation.unit == Unit::Degrees);
      CHECK(rotation.presentation == Presentation::Angle);
      CHECK(std::get<std::int64_t>(rotation.default_value) == 0);
      CHECK(std::get<double>(invocation.parameters.at("radius")) == 15.0);
      spatial_parameters.insert("patchy.filters.lens_blur/radius");
      continue;
    }
    if (actual.identifier == "patchy.filters.iris_blur") {
      using Kind = patchy::FilterParameterKind;
      using Presentation = patchy::FilterParameterPresentation;
      using Scale = patchy::FilterSpatialScale;
      using Unit = patchy::FilterParameterUnit;
      CHECK(actual.catalog.parameters.size() == 7U);
      const auto invocation = registry.default_invocation(actual.identifier);
      const auto& blur = actual.catalog.parameters[0];
      CHECK(blur.key == "blur");
      CHECK(blur.kind == Kind::Double);
      CHECK(blur.minimum == 0.0 && blur.maximum == 500.0);
      CHECK(blur.step == 0.1);
      CHECK(blur.unit == Unit::Pixels);
      CHECK(blur.spatial_scale == Scale::Pixels);
      CHECK(std::get<double>(blur.default_value) == 15.0);
      CHECK(blur.practical_minimum == 0.0);
      CHECK(blur.practical_maximum == 50.0);
      CHECK(actual.catalog.parameters[1].presentation ==
            Presentation::CenterXPercent);
      CHECK(actual.catalog.parameters[2].presentation ==
            Presentation::CenterYPercent);
      CHECK(actual.catalog.parameters[3].presentation == Presentation::Angle);
      const auto& width = actual.catalog.parameters[4];
      const auto& height = actual.catalog.parameters[5];
      const auto& focus = actual.catalog.parameters[6];
      CHECK(width.key == "iris_width");
      CHECK(width.minimum == 1.0 && width.maximum == 200.0);
      CHECK(width.presentation == Presentation::IrisWidthPercent);
      CHECK(std::get<double>(width.default_value) == 50.0);
      CHECK(height.key == "iris_height");
      CHECK(height.minimum == 1.0 && height.maximum == 200.0);
      CHECK(height.presentation == Presentation::IrisHeightPercent);
      CHECK(std::get<double>(height.default_value) == 40.0);
      CHECK(focus.key == "focus");
      CHECK(focus.minimum == 0.0 && focus.maximum == 100.0);
      CHECK(std::get<double>(focus.default_value) == 50.0);
      CHECK(std::get<double>(invocation.parameters.at("blur")) == 15.0);
      spatial_parameters.insert("patchy.filters.iris_blur/blur");
      continue;
    }
    if (actual.identifier == "patchy.filters.tilt_shift_blur") {
      using Kind = patchy::FilterParameterKind;
      using Presentation = patchy::FilterParameterPresentation;
      using Scale = patchy::FilterSpatialScale;
      using Unit = patchy::FilterParameterUnit;
      CHECK(actual.catalog.parameters.size() == 6U);
      const auto invocation = registry.default_invocation(actual.identifier);
      const auto check_double = [&](std::size_t index, std::string_view key,
                                    std::string_view object_name,
                                    double minimum, double maximum,
                                    double default_value, Unit unit,
                                    Scale scale, Presentation presentation) {
        const auto& parameter = actual.catalog.parameters[index];
        CHECK(parameter.key == key);
        CHECK(parameter.control_object_name == object_name);
        CHECK(parameter.kind == Kind::Double);
        CHECK(parameter.minimum == minimum);
        CHECK(parameter.maximum == maximum);
        CHECK(parameter.step == 0.1);
        CHECK(parameter.unit == unit);
        CHECK(parameter.spatial_scale == scale);
        CHECK(parameter.presentation == presentation);
        CHECK(std::get<double>(parameter.default_value) == default_value);
        CHECK(std::get<double>(invocation.parameters.at(std::string(key))) ==
              default_value);
      };
      check_double(0, "blur", "filterBlur", 0.0, 500.0, 15.0,
                   Unit::Pixels, Scale::Pixels, Presentation::Standard);
      CHECK(actual.catalog.parameters[0].practical_minimum == 0.0);
      CHECK(actual.catalog.parameters[0].practical_maximum == 50.0);
      check_double(1, "center_x", "filterCenterX", 0.0, 100.0, 50.0,
                   Unit::Percent, Scale::None,
                   Presentation::CenterXPercent);
      check_double(2, "center_y", "filterCenterY", 0.0, 100.0, 50.0,
                   Unit::Percent, Scale::None,
                   Presentation::CenterYPercent);
      const auto& angle = actual.catalog.parameters[3];
      CHECK(angle.key == "angle");
      CHECK(angle.control_object_name == "filterAngle");
      CHECK(angle.kind == Kind::Integer);
      CHECK(angle.minimum == -180.0 && angle.maximum == 180.0);
      CHECK(angle.step == 1.0);
      CHECK(angle.unit == Unit::Degrees);
      CHECK(angle.spatial_scale == Scale::None);
      CHECK(angle.presentation == Presentation::Angle);
      CHECK(std::get<std::int64_t>(angle.default_value) == 0);
      CHECK(std::get<std::int64_t>(invocation.parameters.at("angle")) == 0);
      check_double(4, "focus_half_width", "filterFocusHalfWidth", 0.0,
                   100.0, 10.0, Unit::Percent, Scale::None,
                   Presentation::TiltFocusHalfWidthPercent);
      check_double(5, "transition_width", "filterTransitionWidth", 0.0,
                   100.0, 20.0, Unit::Percent, Scale::None,
                   Presentation::TiltTransitionWidthPercent);
      for (std::size_t index = 1; index < 6U; ++index) {
        CHECK(!actual.catalog.parameters[index].practical_minimum.has_value());
        CHECK(!actual.catalog.parameters[index].practical_maximum.has_value());
      }
      spatial_parameters.insert("patchy.filters.tilt_shift_blur/blur");
      continue;
    }
    if (actual.identifier == "patchy.filters.add_noise") {
      using Kind = patchy::FilterParameterKind;
      using Unit = patchy::FilterParameterUnit;
      CHECK(actual.catalog.parameters.size() == 4U);
      const auto invocation = registry.default_invocation(actual.identifier);
      const auto& noise_amount = actual.catalog.parameters[0];
      CHECK(noise_amount.key == "amount");
      CHECK(noise_amount.control_object_name == "filterAmount");
      CHECK(noise_amount.kind == Kind::Double);
      CHECK(noise_amount.minimum == 0.1 && noise_amount.maximum == 400.0);
      CHECK(noise_amount.step == 0.1);
      CHECK(noise_amount.unit == Unit::Percent);
      CHECK(std::get<double>(noise_amount.default_value) == 12.5);
      CHECK(noise_amount.practical_minimum == 0.1);
      CHECK(noise_amount.practical_maximum == 100.0);
      const auto& distribution = actual.catalog.parameters[1];
      CHECK(distribution.key == "distribution");
      CHECK(distribution.kind == Kind::Option);
      CHECK(distribution.options.size() == 2U);
      CHECK(distribution.options[0].value == "uniform");
      CHECK(distribution.options[1].value == "gaussian");
      CHECK(std::get<std::string>(distribution.default_value) == "uniform");
      const auto& monochromatic = actual.catalog.parameters[2];
      CHECK(monochromatic.key == "monochromatic");
      CHECK(monochromatic.kind == Kind::Boolean);
      CHECK(!std::get<bool>(monochromatic.default_value));
      const auto& seed = actual.catalog.parameters[3];
      CHECK(seed.key == "seed");
      CHECK(seed.kind == Kind::Integer);
      CHECK(std::get<std::int64_t>(seed.default_value) == 1);
      CHECK(std::get<double>(invocation.parameters.at("amount")) == 12.5);
      CHECK(std::get<std::string>(invocation.parameters.at("distribution")) ==
            "uniform");
      CHECK(!std::get<bool>(invocation.parameters.at("monochromatic")));
      continue;
    }
    const auto center_count = has_center_parameters(actual.identifier) ? 2U : 0U;
    CHECK(actual.catalog.parameters.size() == wanted.defaults.size() + center_count);
    const auto invocation = registry.default_invocation(actual.identifier);
    CHECK(invocation.filter_id == actual.identifier);
    CHECK(invocation.schema_version == 1);
    for (std::size_t parameter_index = 0; parameter_index < wanted.defaults.size(); ++parameter_index) {
      const auto& parameter = actual.catalog.parameters[parameter_index];
      const auto& [key, default_value] = wanted.defaults[parameter_index];
      CHECK(parameter.key == key);
      const auto is_high_pass_radius =
          actual.identifier == "patchy.filters.high_pass" &&
          parameter.key == "radius";
      const auto is_median_radius =
          actual.identifier == "patchy.filters.median" &&
          parameter.key == "radius";
      const auto is_surface_blur_radius =
          actual.identifier == "patchy.filters.surface_blur" &&
          parameter.key == "radius";
      const auto is_unsharp_mask_radius =
          actual.identifier == "patchy.filters.unsharp_mask" &&
          parameter.key == "radius";
      const auto is_gaussian_radius =
          actual.identifier == "patchy.filters.gaussian_blur" &&
          parameter.key == "radius";
      const auto is_fractional_radius =
          is_high_pass_radius || is_median_radius || is_surface_blur_radius ||
          is_unsharp_mask_radius || is_gaussian_radius;
      CHECK(parameter.kind == (is_fractional_radius
                                   ? patchy::FilterParameterKind::Double
                                   : patchy::FilterParameterKind::Integer));
      CHECK(parameter.display_name.size() > 0);
      CHECK(parameter.control_object_name.size() > 0);
      CHECK(parameter.minimum.has_value());
      CHECK(parameter.maximum.has_value());
      const auto expected_step =
          is_median_radius || is_surface_blur_radius
              ? 0.01
              : (is_high_pass_radius || is_unsharp_mask_radius ||
                         is_gaussian_radius
                     ? 0.1
                     : 1.0);
      CHECK(parameter.step == expected_step);
      if (is_fractional_radius) {
        CHECK(std::get<double>(parameter.default_value) ==
              static_cast<double>(default_value));
        CHECK(std::get<double>(invocation.parameters.at(key)) ==
              static_cast<double>(default_value));
      } else {
        CHECK(std::get<std::int64_t>(parameter.default_value) == default_value);
        CHECK(std::get<std::int64_t>(invocation.parameters.at(key)) ==
              default_value);
      }
      CHECK(parameter.presentation ==
            expected_presentation(actual.identifier, parameter.key));
      CHECK(static_cast<double>(default_value) >= *parameter.minimum);
      CHECK(static_cast<double>(default_value) <= *parameter.maximum);
      CHECK(parameter.accepts_legacy_integer == is_gaussian_radius);
      if (is_high_pass_radius || is_unsharp_mask_radius ||
          is_gaussian_radius) {
        CHECK(parameter.minimum == 0.1);
        CHECK(parameter.maximum == 1000.0);
        CHECK(parameter.practical_minimum == 0.1);
        CHECK(parameter.practical_maximum == 100.0);
      } else if (is_median_radius) {
        CHECK(parameter.minimum == 1.0);
        CHECK(parameter.maximum == 500.0);
        CHECK(!parameter.practical_minimum.has_value());
        CHECK(!parameter.practical_maximum.has_value());
      } else if (actual.identifier ==
                     "patchy.filters.dust_and_scratches" &&
                 parameter.key == "radius") {
        CHECK(parameter.minimum == 1.0);
        CHECK(parameter.maximum == 500.0);
        CHECK(!parameter.practical_minimum.has_value());
        CHECK(!parameter.practical_maximum.has_value());
      } else if (is_surface_blur_radius) {
        CHECK(parameter.minimum == 1.0);
        CHECK(parameter.maximum == 100.0);
        CHECK(parameter.practical_minimum == 1.0);
        CHECK(parameter.practical_maximum == 25.0);
      } else if (actual.identifier == "patchy.filters.motion_blur" &&
                 parameter.key == "angle") {
        CHECK(parameter.minimum == -360.0);
        CHECK(parameter.maximum == 360.0);
        CHECK(parameter.practical_minimum == -180.0);
        CHECK(parameter.practical_maximum == 180.0);
      } else if (actual.identifier == "patchy.filters.motion_blur" &&
                 parameter.key == "distance") {
        CHECK(parameter.minimum == 1.0);
        CHECK(parameter.maximum == 2000.0);
        CHECK(parameter.practical_minimum == 1.0);
        CHECK(parameter.practical_maximum == 64.0);
      } else if (actual.identifier == "patchy.filters.emboss" &&
                 parameter.key == "angle") {
        CHECK(parameter.minimum == -360.0);
        CHECK(parameter.maximum == 360.0);
        CHECK(parameter.practical_minimum == -180.0);
        CHECK(parameter.practical_maximum == 180.0);
      } else if (actual.identifier == "patchy.filters.emboss" &&
                 parameter.key == "height") {
        CHECK(parameter.minimum == 1.0);
        CHECK(parameter.maximum == 100.0);
        CHECK(parameter.practical_minimum == 1.0);
        CHECK(parameter.practical_maximum == 24.0);
      } else if (actual.identifier == "patchy.filters.emboss" &&
                 parameter.key == "amount") {
        CHECK(parameter.minimum == 0.0);
        CHECK(parameter.maximum == 500.0);
        CHECK(parameter.practical_minimum == 0.0);
        CHECK(parameter.practical_maximum == 300.0);
      } else if (actual.identifier == "patchy.filters.box_blur" &&
                 parameter.key == "radius") {
        CHECK(parameter.minimum == 1.0);
        CHECK(parameter.maximum == 2000.0);
        CHECK(parameter.practical_minimum == 1.0);
        CHECK(parameter.practical_maximum == 100.0);
      } else {
        CHECK(!parameter.practical_minimum.has_value());
        CHECK(!parameter.practical_maximum.has_value());
      }
      if (parameter.spatial_scale == patchy::FilterSpatialScale::Pixels) {
        spatial_parameters.insert(actual.identifier + "/" + parameter.key);
        CHECK(parameter.unit == patchy::FilterParameterUnit::Pixels);
      }
    }
    if (center_count != 0U) {
      constexpr std::array center_keys{"center_x", "center_y"};
      constexpr std::array center_names{"filterCenterX", "filterCenterY"};
      for (std::size_t center_index = 0; center_index < center_keys.size();
           ++center_index) {
        const auto &parameter = actual.catalog.parameters[
            wanted.defaults.size() + center_index];
        CHECK(parameter.key == center_keys[center_index]);
        CHECK(parameter.control_object_name == center_names[center_index]);
        CHECK(parameter.kind == patchy::FilterParameterKind::Double);
        CHECK(std::get<double>(parameter.default_value) == 50.0);
        CHECK(parameter.minimum == 0.0);
        CHECK(parameter.maximum == 100.0);
        CHECK(parameter.step == 0.1);
        CHECK(parameter.unit == patchy::FilterParameterUnit::Percent);
        CHECK(parameter.spatial_scale == patchy::FilterSpatialScale::None);
        CHECK(parameter.presentation ==
              expected_presentation(actual.identifier, parameter.key));
        CHECK(std::get<double>(invocation.parameters.at(parameter.key)) ==
              50.0);
      }
    }
  }

  const std::unordered_set<std::string> expected_spatial = {
      "patchy.filters.box_blur/radius",          "patchy.filters.unsharp_mask/radius",
      "patchy.filters.gaussian_blur/radius",     "patchy.filters.motion_blur/distance",
      "patchy.filters.emboss/height",             "patchy.filters.glowing_edges/edge_width",
      "patchy.filters.glowing_edges/smoothness",  "patchy.filters.wave/amplitude",
      "patchy.filters.wave/wavelength",           "patchy.filters.clouds/scale",
      "patchy.filters.pixelate/block_size",        "patchy.filters.color_halftone/cell_size",
      "patchy.filters.high_pass/radius",
      "patchy.filters.median/radius",
      "patchy.filters.dust_and_scratches/radius",
      "patchy.filters.surface_blur/radius",
      "patchy.filters.lens_blur/radius",
      "patchy.filters.iris_blur/blur",
      "patchy.filters.tilt_shift_blur/blur",
      "patchy.filters.wind/length",
      "patchy.filters.extrude/size",
      "patchy.filters.extrude/depth",
      "patchy.filters.difference_clouds/scale",
  };
  CHECK(spatial_parameters == expected_spatial);
}

void filter_auto_adjustments_keep_both_execution_paths_identical() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  const char* identifiers[] = {"patchy.filters.auto_tone", "patchy.filters.auto_contrast",
                               "patchy.filters.auto_color"};
  for (const auto* identifier : identifiers) {
    auto legacy_document = make_filter_document();
    auto& legacy_pixels = legacy_document.layers().front().pixels();
    registry.apply(identifier, legacy_pixels);

    auto engine_document = make_filter_document();
    auto& engine_pixels = engine_document.layers().front().pixels();
    registry.apply(registry.default_invocation(identifier), engine_pixels);

    for (std::int32_t y = 0; y < legacy_pixels.height(); ++y) {
      for (std::int32_t x = 0; x < legacy_pixels.width(); ++x) {
        const auto* legacy_px = legacy_pixels.pixel(x, y);
        const auto* engine_px = engine_pixels.pixel(x, y);
        for (std::uint16_t channel = 0; channel < 3; ++channel) {
          CHECK(legacy_px[channel] == engine_px[channel]);
        }
      }
    }

    // At amount 50 the blue corner (originally 134) must land strictly
    // between the original and the full-amount result on all three filters.
    auto blended_document = make_filter_document();
    auto& blended_pixels = blended_document.layers().front().pixels();
    auto invocation = registry.default_invocation(identifier);
    invocation.parameters["amount"] = std::int64_t{50};
    registry.apply(invocation, blended_pixels);
    const auto* blended_px = blended_pixels.pixel(31, 23);
    const auto* full_px = engine_pixels.pixel(31, 23);
    CHECK(blended_px[2] > 134);
    CHECK(blended_px[2] < full_px[2]);
  }
}

void filter_invocations_normalize_scale_and_reject_bad_data() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  auto gaussian = registry.default_invocation("patchy.filters.gaussian_blur",
                                              patchy::RgbColor{1, 2, 3}, patchy::RgbColor{4, 5, 6});
  gaussian.parameters.erase("radius");
  gaussian.parameters["future_parameter"] = std::string("ignored");
  const auto normalized = registry.normalize(gaussian);
  CHECK(normalized.has_value());
  CHECK(normalized->parameters.size() == 1);
  CHECK(std::get<double>(normalized->parameters.at("radius")) == 2.0);
  CHECK(normalized->foreground.red == 1);
  CHECK(normalized->background.blue == 6);

  // Recipes and Saved Looks from before the decimal radius stored integers;
  // they still normalize, widened to doubles.
  gaussian.parameters["radius"] = std::int64_t{999};
  const auto kept = registry.normalize(gaussian);
  CHECK(kept.has_value());
  CHECK(std::get<double>(kept->parameters.at("radius")) == 999.0);
  gaussian.parameters["radius"] = std::int64_t{5000};
  const auto clamped = registry.normalize(gaussian);
  CHECK(clamped.has_value());
  CHECK(std::get<double>(clamped->parameters.at("radius")) == 1000.0);
  gaussian.parameters["radius"] = 0.05;
  const auto floored = registry.normalize(gaussian);
  CHECK(floored.has_value());
  CHECK(std::get<double>(floored->parameters.at("radius")) == 0.1);
  gaussian.parameters["radius"] = 2.5;
  CHECK(registry.supports(gaussian));
  gaussian.parameters["radius"] = std::string("2");
  CHECK(!registry.supports(gaussian));
  gaussian.parameters["radius"] = std::int64_t{2};
  gaussian.schema_version = 2;
  CHECK(!registry.supports(gaussian));
  gaussian.schema_version = 1;
  gaussian.filter_id = "patchy.filters.missing";
  CHECK(!registry.supports(gaussian));

  auto high_pass = registry.default_invocation("patchy.filters.high_pass");
  CHECK(std::abs(std::get<double>(
                     high_pass.parameters.at("radius")) -
                 10.0) < 0.000001);
  high_pass.parameters["radius"] = 999.0;
  const auto clamped_high_pass = registry.normalize(high_pass);
  CHECK(clamped_high_pass.has_value());
  CHECK(std::abs(std::get<double>(
                     clamped_high_pass->parameters.at("radius")) -
                 999.0) < 0.000001);
  high_pass.parameters["radius"] = 2000.0;
  const auto maximum_high_pass = registry.normalize(high_pass);
  CHECK(maximum_high_pass.has_value());
  CHECK(std::abs(std::get<double>(
                     maximum_high_pass->parameters.at("radius")) -
                 1000.0) < 0.000001);
  high_pass.parameters["radius"] = std::int64_t{4};
  CHECK(!registry.supports(high_pass));

  auto median = registry.default_invocation("patchy.filters.median");
  CHECK(std::abs(std::get<double>(median.parameters.at("radius")) - 1.0) <
        0.000001);
  median.parameters["radius"] = 499.75;
  const auto normalized_median = registry.normalize(median);
  CHECK(normalized_median.has_value());
  CHECK(std::abs(std::get<double>(
                     normalized_median->parameters.at("radius")) -
                 499.75) < 0.000001);
  CHECK(!registry.translation_invariant_support(*normalized_median)
             .has_value());
  median.parameters["radius"] = 900.0;
  const auto maximum_median = registry.normalize(median);
  CHECK(maximum_median.has_value());
  CHECK(std::abs(std::get<double>(
                     maximum_median->parameters.at("radius")) -
                 500.0) < 0.000001);
  median.parameters["radius"] = 0.5;
  const auto minimum_median = registry.normalize(median);
  CHECK(minimum_median.has_value());
  CHECK(std::abs(std::get<double>(
                     minimum_median->parameters.at("radius")) -
                 1.0) < 0.000001);
  median.parameters["radius"] = std::int64_t{2};
  CHECK(!registry.supports(median));

  auto dust =
      registry.default_invocation("patchy.filters.dust_and_scratches");
  CHECK(std::get<std::int64_t>(dust.parameters.at("radius")) == 1);
  CHECK(std::get<std::int64_t>(dust.parameters.at("threshold")) == 0);
  dust.parameters["radius"] = std::int64_t{750};
  dust.parameters["threshold"] = std::int64_t{-20};
  const auto normalized_dust = registry.normalize(dust);
  CHECK(normalized_dust.has_value());
  CHECK(std::get<std::int64_t>(
            normalized_dust->parameters.at("radius")) == 500);
  CHECK(std::get<std::int64_t>(
            normalized_dust->parameters.at("threshold")) == 0);
  CHECK(!registry.translation_invariant_support(*normalized_dust)
             .has_value());
  dust.parameters["radius"] = std::int64_t{20};
  dust.parameters["threshold"] = std::int64_t{23};
  const auto scaled_dust = registry.scale(dust, 0.25);
  CHECK(scaled_dust.has_value());
  CHECK(std::get<std::int64_t>(scaled_dust->parameters.at("radius")) == 5);
  CHECK(std::get<std::int64_t>(scaled_dust->parameters.at("threshold")) ==
        23);
  dust.parameters["radius"] = 2.0;
  CHECK(!registry.supports(dust));
  dust = registry.default_invocation("patchy.filters.dust_and_scratches");
  dust.parameters["threshold"] = 4.0;
  CHECK(!registry.supports(dust));

  auto surface = registry.default_invocation("patchy.filters.surface_blur");
  CHECK(std::abs(std::get<double>(surface.parameters.at("radius")) - 5.0) <
        0.000001);
  CHECK(std::get<std::int64_t>(surface.parameters.at("threshold")) == 15);
  surface.parameters["radius"] = 250.0;
  surface.parameters["threshold"] = std::int64_t{1};
  const auto normalized_surface = registry.normalize(surface);
  CHECK(normalized_surface.has_value());
  CHECK(std::abs(std::get<double>(
                     normalized_surface->parameters.at("radius")) -
                 100.0) < 0.000001);
  CHECK(std::get<std::int64_t>(
            normalized_surface->parameters.at("threshold")) == 2);
  CHECK(!registry.translation_invariant_support(*normalized_surface)
             .has_value());
  surface.parameters["radius"] = 10.0;
  surface.parameters["threshold"] = std::int64_t{31};
  const auto scaled_surface = registry.scale(surface, 0.25);
  CHECK(scaled_surface.has_value());
  CHECK(std::abs(std::get<double>(
                     scaled_surface->parameters.at("radius")) -
                 2.5) < 0.000001);
  CHECK(std::get<std::int64_t>(
            scaled_surface->parameters.at("threshold")) == 31);
  surface.parameters["radius"] = std::int64_t{2};
  CHECK(!registry.supports(surface));
  surface = registry.default_invocation("patchy.filters.surface_blur");
  surface.parameters["threshold"] = 31.0;
  CHECK(!registry.supports(surface));

  auto tilt =
      registry.default_invocation("patchy.filters.tilt_shift_blur");
  CHECK(std::get<double>(tilt.parameters.at("blur")) == 15.0);
  CHECK(std::get<double>(tilt.parameters.at("center_x")) == 50.0);
  CHECK(std::get<double>(tilt.parameters.at("center_y")) == 50.0);
  CHECK(std::get<std::int64_t>(tilt.parameters.at("angle")) == 0);
  CHECK(std::get<double>(tilt.parameters.at("focus_half_width")) == 10.0);
  CHECK(std::get<double>(tilt.parameters.at("transition_width")) == 20.0);
  tilt.parameters["blur"] = 900.0;
  tilt.parameters["center_x"] = -5.0;
  tilt.parameters["center_y"] = 105.0;
  tilt.parameters["angle"] = std::int64_t{240};
  tilt.parameters["focus_half_width"] = -1.0;
  tilt.parameters["transition_width"] = 120.0;
  const auto normalized_tilt = registry.normalize(tilt);
  CHECK(normalized_tilt.has_value());
  CHECK(std::get<double>(normalized_tilt->parameters.at("blur")) == 500.0);
  CHECK(std::get<double>(normalized_tilt->parameters.at("center_x")) == 0.0);
  CHECK(std::get<double>(normalized_tilt->parameters.at("center_y")) ==
        100.0);
  CHECK(std::get<std::int64_t>(normalized_tilt->parameters.at("angle")) ==
        180);
  CHECK(std::get<double>(
            normalized_tilt->parameters.at("focus_half_width")) == 0.0);
  CHECK(std::get<double>(
            normalized_tilt->parameters.at("transition_width")) == 100.0);
  CHECK(!registry.translation_invariant_support(*normalized_tilt)
             .has_value());
  tilt = registry.default_invocation("patchy.filters.tilt_shift_blur");
  tilt.parameters["blur"] = 40.0;
  tilt.parameters["center_x"] = 25.5;
  tilt.parameters["center_y"] = 75.5;
  tilt.parameters["angle"] = std::int64_t{-37};
  tilt.parameters["focus_half_width"] = 12.5;
  tilt.parameters["transition_width"] = 32.5;
  const auto scaled_tilt = registry.scale(tilt, 0.25);
  CHECK(scaled_tilt.has_value());
  CHECK(std::get<double>(scaled_tilt->parameters.at("blur")) == 10.0);
  CHECK(std::get<double>(scaled_tilt->parameters.at("center_x")) == 25.5);
  CHECK(std::get<double>(scaled_tilt->parameters.at("center_y")) == 75.5);
  CHECK(std::get<std::int64_t>(scaled_tilt->parameters.at("angle")) == -37);
  CHECK(std::get<double>(
            scaled_tilt->parameters.at("focus_half_width")) == 12.5);
  CHECK(std::get<double>(
            scaled_tilt->parameters.at("transition_width")) == 32.5);
  tilt.parameters["blur"] = std::int64_t{40};
  CHECK(!registry.supports(tilt));
  tilt = registry.default_invocation("patchy.filters.tilt_shift_blur");
  tilt.parameters["angle"] = 10.0;
  CHECK(!registry.supports(tilt));

  auto wave = registry.default_invocation("patchy.filters.wave");
  const auto scaled_wave = registry.scale(wave, 0.25);
  CHECK(scaled_wave.has_value());
  CHECK(std::get<std::int64_t>(scaled_wave->parameters.at("amplitude")) == 3);
  CHECK(std::get<std::int64_t>(scaled_wave->parameters.at("wavelength")) == 12);
  CHECK(std::get<std::int64_t>(scaled_wave->parameters.at("phase")) == 0);
  auto twirl = registry.default_invocation("patchy.filters.twirl");
  const auto scaled_twirl = registry.scale(twirl, 0.25);
  CHECK(scaled_twirl.has_value());
  CHECK(std::get<std::int64_t>(scaled_twirl->parameters.at("radius")) == 100);
  CHECK(std::get<double>(scaled_twirl->parameters.at("center_x")) == 50.0);
  CHECK(std::get<double>(scaled_twirl->parameters.at("center_y")) == 50.0);
  CHECK(!registry.scale(twirl, 0.0).has_value());

  auto radial = registry.default_invocation("patchy.filters.radial_blur");
  radial.parameters["center_x"] = 17.5;
  radial.parameters["center_y"] = 82.5;
  const auto scaled_radial = registry.scale(radial, 0.125);
  CHECK(scaled_radial.has_value());
  CHECK(std::get<double>(scaled_radial->parameters.at("center_x")) == 17.5);
  CHECK(std::get<double>(scaled_radial->parameters.at("center_y")) == 82.5);
  radial.parameters.erase("center_x");
  const auto normalized_radial = registry.normalize(radial);
  CHECK(normalized_radial.has_value());
  CHECK(std::get<double>(normalized_radial->parameters.at("center_x")) == 50.0);
  radial.parameters["center_x"] = std::int64_t{25};
  CHECK(!registry.supports(radial));

  patchy::FilterCatalogMetadata custom_catalog;
  custom_catalog.schema_version = 1;
  custom_catalog.parameters = {
      patchy::FilterParameterDefinition{"real", "Real", "testReal", patchy::FilterParameterKind::Double,
                                        1.5, 0.0, 2.0, 0.1},
      patchy::FilterParameterDefinition{"flag", "Flag", "testFlag", patchy::FilterParameterKind::Boolean,
                                        true},
      patchy::FilterParameterDefinition{
          "option", "Option", "testOption", patchy::FilterParameterKind::Option, std::string("one"),
          std::nullopt, std::nullopt, std::nullopt, patchy::FilterParameterUnit::None,
          patchy::FilterSpatialScale::None,
          {patchy::FilterParameterOption{"one", "One"}, patchy::FilterParameterOption{"two", "Two"}}},
  };
  custom_catalog.execute = [](const patchy::FilterRegistry&, const patchy::FilterInvocation&,
                              patchy::PixelBuffer&, const patchy::FilterProgress*) {};
  registry.register_filter(
      {"test.filters.typed", "Typed", [](patchy::PixelBuffer&) {}, std::move(custom_catalog)});
  auto typed = registry.default_invocation("test.filters.typed");
  CHECK(registry.supports(typed));
  typed.parameters["real"] = 5.0;
  const auto typed_clamped = registry.normalize(typed);
  CHECK(typed_clamped.has_value());
  CHECK(std::get<double>(typed_clamped->parameters.at("real")) == 2.0);
  typed.parameters["real"] = std::int64_t{1};
  CHECK(!registry.supports(typed));
  typed = registry.default_invocation("test.filters.typed");
  typed.parameters["option"] = std::string("missing");
  CHECK(!registry.supports(typed));
  typed = registry.default_invocation("test.filters.typed");
  typed.parameters["flag"] = std::string("true");
  CHECK(!registry.supports(typed));
}

// Emboss, Pixel Mosaic and Radial Blur run both execution paths through one kernel
// (filter_kernels.cpp). Their legacy defaults always equalled the named defaults;
// this pins that the shared body keeps them equal, on RGBA and on RGB input.
void filter_legacy_and_named_defaults_share_kernels() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto fill = [](patchy::PixelBuffer &buffer) {
    for (std::int32_t y = 0; y < buffer.height(); ++y) {
      for (std::int32_t x = 0; x < buffer.width(); ++x) {
        auto *pixel = buffer.pixel(x, y);
        pixel[0] = static_cast<std::uint8_t>((x * 37 + y * 5) % 256);
        pixel[1] = static_cast<std::uint8_t>((x * 13 + y * 31) % 256);
        pixel[2] = static_cast<std::uint8_t>((x * 23 + y * 17) % 256);
        if (buffer.format().channels >= 4) {
          pixel[3] = static_cast<std::uint8_t>(x % 3 == 0 ? 90 : 255);
        }
      }
    }
  };
  const auto equal_pixels = [](const patchy::PixelBuffer &left,
                               const patchy::PixelBuffer &right) {
    return left.format() == right.format() && left.width() == right.width() &&
           left.height() == right.height() &&
           std::equal(left.data().begin(), left.data().end(),
                      right.data().begin());
  };
  for (const auto format : {patchy::PixelFormat::rgba8(), patchy::PixelFormat::rgb8()}) {
    patchy::PixelBuffer source(19, 11, format);
    fill(source);
    for (const auto *identifier : {"patchy.filters.emboss", "patchy.filters.pixelate",
                                   "patchy.filters.radial_blur"}) {
      auto legacy = source;
      registry.apply(identifier, legacy);
      auto named = source;
      registry.apply(registry.default_invocation(identifier), named);
      CHECK(equal_pixels(legacy, named));
      CHECK(!equal_pixels(legacy, source));
    }
  }
}

void filter_centers_preserve_defaults_move_effects_and_survive_padding() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  patchy::PixelBuffer source(17, 13, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < source.height(); ++y) {
    for (std::int32_t x = 0; x < source.width(); ++x) {
      auto *pixel = source.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>((x * 31 + y * 7) % 256);
      pixel[1] = static_cast<std::uint8_t>((x * 11 + y * 29) % 256);
      pixel[2] = static_cast<std::uint8_t>((x * 19 + y * 13) % 256);
      pixel[3] = 255;
    }
  }
  const auto equal_pixels = [](const patchy::PixelBuffer &left,
                               const patchy::PixelBuffer &right) {
    return left.format() == right.format() && left.width() == right.width() &&
           left.height() == right.height() &&
           std::equal(left.data().begin(), left.data().end(),
                      right.data().begin());
  };

  // These three named defaults historically matched the legacy wrapper. The
  // newly appended 50/50 center parameters must not move that output.
  for (const auto *identifier : {"patchy.filters.radial_blur",
                                 "patchy.filters.twirl",
                                 "patchy.filters.pinch_bloat"}) {
    auto legacy = source;
    registry.apply(identifier, legacy);
    auto named = source;
    registry.apply(registry.default_invocation(identifier), named);
    CHECK(equal_pixels(legacy, named));
  }

  auto vignette_source = solid_rgb(9, 7, 255, 255, 255);
  registry.apply(registry.default_invocation("patchy.filters.vignette"),
                 vignette_source);
  CHECK(vignette_source.pixel(4, 3)[0] == 255);
  CHECK(vignette_source.pixel(0, 0)[0] == 115);

  for (const auto *identifier : {"patchy.filters.radial_blur",
                                 "patchy.filters.twirl",
                                 "patchy.filters.pinch_bloat",
                                 "patchy.filters.vignette"}) {
    auto centered = source;
    auto centered_invocation = registry.default_invocation(identifier);
    registry.apply(centered_invocation, centered);

    auto explicit_center = source;
    centered_invocation.parameters["center_x"] = 50.0;
    centered_invocation.parameters["center_y"] = 50.0;
    registry.apply(centered_invocation, explicit_center);
    CHECK(equal_pixels(centered, explicit_center));

    auto moved = source;
    auto moved_invocation = registry.default_invocation(identifier);
    moved_invocation.parameters["center_x"] = 25.0;
    moved_invocation.parameters["center_y"] = 75.0;
    registry.apply(moved_invocation, moved);
    CHECK(!equal_pixels(centered, moved));
    for (std::uint16_t channel = 0; channel < 4; ++channel) {
      CHECK(moved.pixel(4, 9)[channel] == source.pixel(4, 9)[channel]);
    }
  }

  // Radial Blur grows an RGBA buffer before execution. The center percentage
  // is relative to the unpadded source and must be remapped for that temporary
  // buffer, otherwise this stationary center pixel loses alpha after growth.
  patchy::PixelBuffer point_source(11, 11, patchy::PixelFormat::rgba8());
  point_source.clear(0);
  for (std::uint16_t channel = 0; channel < 4; ++channel) {
    point_source.pixel(2, 8)[channel] = 255;
  }
  auto off_center_radial =
      registry.default_invocation("patchy.filters.radial_blur");
  off_center_radial.parameters["center_x"] = 20.0;
  off_center_radial.parameters["center_y"] = 80.0;
  CHECK(registry.output_margin(off_center_radial, 11, 11) > 0);
  auto edge_center_radial =
      registry.default_invocation("patchy.filters.radial_blur");
  edge_center_radial.parameters["center_x"] = 0.0;
  edge_center_radial.parameters["center_y"] = 50.0;
  // The far corners of a 1024px layer sweep well beyond the old 256px safety
  // cap. Output growth must follow the actual sampled geometry so the halo is
  // not clipped before rendering.
  CHECK(registry.output_margin(edge_center_radial, 1024, 1024) > 600);
  const patchy::Rect point_bounds{100, 200, 11, 11};
  const auto confined =
      registry.render(off_center_radial, point_source, point_bounds, false);
  const auto expanded =
      registry.render(off_center_radial, point_source, point_bounds, true);
  const auto expanded_center_x = point_bounds.x + 2 - expanded.bounds.x;
  const auto expanded_center_y = point_bounds.y + 8 - expanded.bounds.y;
  CHECK(expanded_center_x >= 0 &&
        expanded_center_x < expanded.pixels.width());
  CHECK(expanded_center_y >= 0 &&
        expanded_center_y < expanded.pixels.height());
  for (std::uint16_t channel = 0; channel < 4; ++channel) {
    CHECK(expanded.pixels.pixel(expanded_center_x,
                                expanded_center_y)[channel] ==
          confined.pixels.pixel(2, 8)[channel]);
  }
}

void filter_named_engine_recipes_bounds_colors_and_legacy_stay_distinct() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  auto posterize_source = solid_rgb(1, 1, 50, 50, 50);
  auto legacy_posterize = posterize_source;
  registry.apply("patchy.filters.posterize", legacy_posterize);
  CHECK(legacy_posterize.pixel(0, 0)[0] == 0);
  auto named_posterize = posterize_source;
  registry.apply(registry.default_invocation("patchy.filters.posterize"), named_posterize);
  // Photoshop's floor buckets: at the default 4 levels the named recipe now agrees with
  // the legacy (value / 64) * 85 form.
  CHECK(named_posterize.pixel(0, 0)[0] == 0);

  patchy::PixelBuffer blur_source(5, 5, patchy::PixelFormat::rgb8());
  blur_source.pixel(2, 2)[0] = 255;
  blur_source.pixel(2, 2)[1] = 255;
  blur_source.pixel(2, 2)[2] = 255;
  auto legacy_gaussian = blur_source;
  registry.apply("patchy.filters.gaussian_blur", legacy_gaussian);
  CHECK(legacy_gaussian.pixel(2, 2)[0] == 36);
  // The named path is Photoshop's calibrated Gaussian (radius 2.0 default),
  // deliberately distinct from the legacy wrapper's fixed 5-tap kernel.
  auto named_gaussian = blur_source;
  registry.apply(registry.default_invocation("patchy.filters.gaussian_blur"), named_gaussian);
  auto staged_dot = patchy::PixelBuffer(5, 5, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 5; ++y) {
    for (int x = 0; x < 5; ++x) {
      auto* px = staged_dot.pixel(x, y);
      px[0] = px[1] = px[2] = blur_source.pixel(x, y)[0];
      px[3] = 255;
    }
  }
  const auto photoshop_dot = patchy::render_photoshop_gaussian_blur(staged_dot, patchy::Rect{0, 0, 5, 5}, 2.0);
  CHECK(named_gaussian.pixel(2, 2)[0] == photoshop_dot.pixels.pixel(2, 2)[0]);
  CHECK(named_gaussian.pixel(2, 2)[0] != legacy_gaussian.pixel(2, 2)[0]);

  auto clouds = registry.default_invocation("patchy.filters.clouds", patchy::RgbColor{240, 20, 10},
                                            patchy::RgbColor{5, 15, 230});
  auto cloud_pixels = solid_rgba(32, 24, 0, 0, 0, 0);
  registry.apply(clouds, cloud_pixels);
  bool saw_red_bias = false;
  bool saw_blue_bias = false;
  for (std::int32_t y = 0; y < cloud_pixels.height(); ++y) {
    for (std::int32_t x = 0; x < cloud_pixels.width(); ++x) {
      const auto* px = cloud_pixels.pixel(x, y);
      CHECK(px[3] == 255);
      saw_red_bias = saw_red_bias || px[0] > px[2];
      saw_blue_bias = saw_blue_bias || px[2] > px[0];
    }
  }
  CHECK(saw_red_bias);
  CHECK(saw_blue_bias);

  auto rgba_source = solid_rgba(24, 24, 220, 28, 24, 255);
  auto box = registry.default_invocation("patchy.filters.box_blur");
  box.parameters["radius"] = std::int64_t{4};
  CHECK(registry.output_margin(box, 24, 24) == 4);
  CHECK(registry.translation_invariant_support(box) == 4);
  const patchy::Rect source_bounds{10, 20, 24, 24};
  const auto grown = registry.render(box, rgba_source, source_bounds);
  CHECK(grown.bounds.x == 6);
  CHECK(grown.bounds.y == 16);
  CHECK(grown.bounds.width == 32);
  CHECK(grown.bounds.height == 32);
  CHECK(grown.pixels.width() == 32);
  const auto confined = registry.render(box, rgba_source, source_bounds, false);
  CHECK(confined.bounds.x == source_bounds.x);
  CHECK(confined.bounds.width == source_bounds.width);
  CHECK(confined.pixels.width() == rgba_source.width());
  auto motion = registry.default_invocation("patchy.filters.motion_blur");
  motion.parameters["distance"] = std::int64_t{12};
  CHECK(registry.translation_invariant_support(motion) == 13);
  CHECK(!registry.translation_invariant_support(
             registry.default_invocation("patchy.filters.clouds"))
             .has_value());

  const auto recipe_source = solid_rgb(4, 3, 20, 40, 80);
  const auto invert = registry.default_invocation("patchy.filters.invert");
  patchy::FilterRecipe twice{{patchy::FilterRecipeEntry{invert}, patchy::FilterRecipeEntry{invert}}};
  auto twice_pixels = recipe_source;
  registry.apply(twice, twice_pixels);
  CHECK(std::equal(twice_pixels.data().begin(), twice_pixels.data().end(), recipe_source.data().begin()));
  patchy::FilterRecipe disabled{{patchy::FilterRecipeEntry{invert, false}}};
  auto disabled_pixels = recipe_source;
  registry.apply(disabled, disabled_pixels);
  CHECK(std::equal(disabled_pixels.data().begin(), disabled_pixels.data().end(), recipe_source.data().begin()));
  patchy::FilterRecipe transparent{{patchy::FilterRecipeEntry{invert, true, 0.0}}};
  auto transparent_pixels = recipe_source;
  registry.apply(transparent, transparent_pixels);
  CHECK(std::equal(transparent_pixels.data().begin(), transparent_pixels.data().end(),
                   recipe_source.data().begin()));
  patchy::FilterRecipe multiply{{patchy::FilterRecipeEntry{invert, true, 0.5,
                                                           patchy::BlendMode::Multiply}}};
  auto multiply_pixels = recipe_source;
  registry.apply(multiply, multiply_pixels);
  CHECK(!std::equal(multiply_pixels.data().begin(), multiply_pixels.data().end(),
                    recipe_source.data().begin()));
  patchy::FilterRecipe pass_through{{patchy::FilterRecipeEntry{invert, true, 1.0,
                                                               patchy::BlendMode::PassThrough}}};
  CHECK(!registry.supports(pass_through));
  patchy::FilterRecipe bad_opacity{{patchy::FilterRecipeEntry{invert, true, 1.5}}};
  CHECK(!registry.supports(bad_opacity));

  bool saw_blur = false;
  patchy::FilterProgress progress{[&](int completed, int, patchy::FilterProgressStage stage) {
    saw_blur = saw_blur || stage == patchy::FilterProgressStage::Blurring;
    return completed < 2;
  }};
  bool cancelled = false;
  try {
    auto pixels = solid_rgb(32, 32, 80, 120, 160);
    registry.apply(registry.default_invocation("patchy.filters.gaussian_blur"), pixels, &progress);
  } catch (const patchy::FilterCancelled&) {
    cancelled = true;
  }
  CHECK(cancelled);
  CHECK(saw_blur);
}

void filter_recipe_opacity_interpolates_rgba_results() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto invert = registry.default_invocation("patchy.filters.invert");

  // A replacement filter that preserves alpha must not inflate that alpha when
  // its recipe opacity is below 100%.
  auto equal_alpha = solid_rgba(1, 1, 20, 40, 80, 128);
  const patchy::FilterRecipe half_invert{
      {patchy::FilterRecipeEntry{invert, true, 0.5, patchy::BlendMode::Normal}}};
  registry.apply(half_invert, equal_alpha);
  const auto* equal_px = equal_alpha.pixel(0, 0);
  CHECK(equal_px[0] == 128);
  CHECK(equal_px[1] == 128);
  CHECK(equal_px[2] == 128);
  CHECK(equal_px[3] == 128);

  auto box = registry.default_invocation("patchy.filters.box_blur");
  box.parameters["radius"] = std::int64_t{2};
  const patchy::Rect bounds{10, 20, 7, 7};
  const auto opaque_red = solid_rgba(7, 7, 220, 28, 24, 255);
  const auto full_blur = registry.render(box, opaque_red, bounds);
  const patchy::FilterRecipe half_blur{
      {patchy::FilterRecipeEntry{box, true, 0.5, patchy::BlendMode::Normal}}};
  const auto faded_blur = registry.render(half_blur, opaque_red, bounds);
  CHECK(faded_blur.bounds.x == full_blur.bounds.x);
  CHECK(faded_blur.bounds.y == full_blur.bounds.y);
  CHECK(faded_blur.pixels.width() == full_blur.pixels.width());
  const auto halo_y = full_blur.pixels.height() / 2;
  const auto* full_halo = full_blur.pixels.pixel(0, halo_y);
  const auto* faded_halo = faded_blur.pixels.pixel(0, halo_y);
  CHECK(full_halo[3] > 0 && full_halo[3] < 255);
  constexpr std::uint64_t kOpacityScale = 65535U;
  constexpr std::uint64_t kHalfWeight = 32768U;
  const auto expected_halo_alpha = static_cast<std::uint8_t>(
      (static_cast<std::uint64_t>(full_halo[3]) * kHalfWeight + kOpacityScale / 2U) /
      kOpacityScale);
  CHECK(faded_halo[3] == expected_halo_alpha);
  CHECK(faded_halo[0] == full_halo[0]);
  CHECK(faded_halo[1] == full_halo[1]);
  CHECK(faded_halo[2] == full_halo[2]);

  // A non-Normal entry still keeps the filtered color on source-only expanded
  // pixels instead of blending that halo against transparent black.
  const patchy::FilterRecipe multiply_blur{
      {patchy::FilterRecipeEntry{box, true, 0.5, patchy::BlendMode::Multiply}}};
  const auto multiplied_blur = registry.render(multiply_blur, opaque_red, bounds);
  const auto* multiplied_halo = multiplied_blur.pixels.pixel(0, halo_y);
  CHECK(multiplied_halo[3] == expected_halo_alpha);
  CHECK(multiplied_halo[0] == full_halo[0]);
  CHECK(multiplied_halo[1] == full_halo[1]);
  CHECK(multiplied_halo[2] == full_halo[2]);

  // When the filter itself changes coverage, opacity interpolates toward that
  // replacement alpha rather than compositing it over the old coverage.
  patchy::PixelBuffer alpha_source(3, 1, patchy::PixelFormat::rgba8());
  alpha_source.clear(0);
  auto* center = alpha_source.pixel(1, 0);
  center[0] = 200;
  center[1] = 40;
  center[2] = 20;
  center[3] = 255;
  auto radius_one = registry.default_invocation("patchy.filters.box_blur");
  auto filtered_alpha = alpha_source;
  registry.apply(radius_one, filtered_alpha);
  CHECK(filtered_alpha.pixel(1, 0)[3] == 85);
  const patchy::FilterRecipe half_alpha{
      {patchy::FilterRecipeEntry{radius_one, true, 0.5, patchy::BlendMode::Normal}}};
  auto interpolated_alpha = alpha_source;
  registry.apply(half_alpha, interpolated_alpha);
  const auto* interpolated_center = interpolated_alpha.pixel(1, 0);
  CHECK(interpolated_center[0] == 200);
  CHECK(interpolated_center[1] == 40);
  CHECK(interpolated_center[2] == 20);
  CHECK(interpolated_center[3] == 170);
}

void filter_recipe_native_smart_filter_mapping_is_all_or_nothing() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  auto first = registry.default_invocation(
      "patchy.filters.gaussian_blur", patchy::RgbColor{1, 2, 3},
      patchy::RgbColor{4, 5, 6});
  first.parameters["radius"] = std::int64_t{3};
  auto second = first;
  second.parameters["radius"] = std::int64_t{9};
  auto high_pass =
      registry.default_invocation("patchy.filters.high_pass");
  high_pass.parameters["radius"] = 4.25;
  auto median = registry.default_invocation("patchy.filters.median");
  median.parameters["radius"] = 7.5;
  auto dust =
      registry.default_invocation("patchy.filters.dust_and_scratches");
  dust.parameters["radius"] = std::int64_t{7};
  dust.parameters["threshold"] = std::int64_t{23};
  auto surface = registry.default_invocation("patchy.filters.surface_blur");
  surface.parameters["radius"] = 9.25;
  surface.parameters["threshold"] = std::int64_t{31};
  auto unsharp = registry.default_invocation("patchy.filters.unsharp_mask");
  unsharp.parameters["amount"] = std::int64_t{225};
  unsharp.parameters["radius"] = 4.75;
  unsharp.parameters["threshold"] = std::int64_t{11};
  auto motion = registry.default_invocation("patchy.filters.motion_blur");
  motion.parameters["angle"] = std::int64_t{-61};
  motion.parameters["distance"] = std::int64_t{27};
  auto mosaic = registry.default_invocation("patchy.filters.pixelate");
  mosaic.parameters["block_size"] = std::int64_t{12};
  auto emboss = registry.default_invocation("patchy.filters.emboss");
  emboss.parameters["angle"] = std::int64_t{-22};
  emboss.parameters["height"] = std::int64_t{24};
  emboss.parameters["amount"] = std::int64_t{450};
  auto box_blur = registry.default_invocation("patchy.filters.box_blur");
  box_blur.parameters["radius"] = std::int64_t{9};
  const patchy::FilterRecipe recipe{{
      patchy::FilterRecipeEntry{first, true, 0.37,
                                patchy::BlendMode::Multiply},
      patchy::FilterRecipeEntry{high_pass, true, 0.75,
                                patchy::BlendMode::Overlay},
      patchy::FilterRecipeEntry{median, true, 0.5,
                                patchy::BlendMode::SoftLight},
      patchy::FilterRecipeEntry{dust, true, 0.25, patchy::BlendMode::Screen},
      patchy::FilterRecipeEntry{surface, true, 0.8, patchy::BlendMode::Color},
      patchy::FilterRecipeEntry{unsharp, true, 0.6,
                                patchy::BlendMode::Luminosity},
      patchy::FilterRecipeEntry{motion, true, 0.4, patchy::BlendMode::Lighten},
      patchy::FilterRecipeEntry{mosaic, true, 0.7, patchy::BlendMode::Darken},
      patchy::FilterRecipeEntry{emboss, true, 0.9,
                                patchy::BlendMode::HardLight},
      patchy::FilterRecipeEntry{box_blur, true, 0.55,
                                patchy::BlendMode::Lighten},
      patchy::FilterRecipeEntry{second, false, 1.0, patchy::BlendMode::Normal},
  }};
  const auto mapped =
      patchy::smart_filter_entries_from_recipe(recipe, registry);
  CHECK(mapped.has_value() && mapped->size() == 11U);
  CHECK((*mapped)[0].kind == patchy::SmartFilterKind::GaussianBlur);
  CHECK((*mapped)[0].enabled);
  CHECK(std::abs((*mapped)[0].opacity - 0.37) < 0.000001);
  CHECK((*mapped)[0].blend_mode == patchy::BlendMode::Multiply);
  CHECK((*mapped)[0].foreground.red == 1U);
  CHECK((*mapped)[0].background.blue == 6U);
  CHECK(std::abs(std::get<patchy::GaussianBlurSmartFilter>(
                     (*mapped)[0].parameters)
                     .radius_pixels -
                 3.0) < 0.000001);
  CHECK((*mapped)[1].kind == patchy::SmartFilterKind::HighPass);
  CHECK((*mapped)[1].enabled);
  CHECK(std::abs((*mapped)[1].opacity - 0.75) < 0.000001);
  CHECK((*mapped)[1].blend_mode == patchy::BlendMode::Overlay);
  CHECK(std::abs(std::get<patchy::HighPassSmartFilter>(
                     (*mapped)[1].parameters)
                     .radius_pixels -
                 4.25) < 0.000001);
  CHECK((*mapped)[2].kind == patchy::SmartFilterKind::Median);
  CHECK((*mapped)[2].enabled);
  CHECK(std::abs((*mapped)[2].opacity - 0.5) < 0.000001);
  CHECK((*mapped)[2].blend_mode == patchy::BlendMode::SoftLight);
  CHECK(std::abs(std::get<patchy::MedianSmartFilter>(
                     (*mapped)[2].parameters)
                     .radius_pixels -
                 7.5) < 0.000001);
  CHECK((*mapped)[3].kind == patchy::SmartFilterKind::DustAndScratches);
  CHECK((*mapped)[3].native_name == "Dust && Scratches...");
  CHECK((*mapped)[3].native_class_id == "DstS");
  CHECK((*mapped)[3].native_filter_id == 0x44737453U);
  CHECK((*mapped)[3].enabled);
  CHECK(std::abs((*mapped)[3].opacity - 0.25) < 0.000001);
  CHECK((*mapped)[3].blend_mode == patchy::BlendMode::Screen);
  CHECK(std::get<patchy::DustAndScratchesSmartFilter>(
            (*mapped)[3].parameters)
            .radius_pixels == 7);
  CHECK(std::get<patchy::DustAndScratchesSmartFilter>(
            (*mapped)[3].parameters)
            .threshold == 23);
  CHECK((*mapped)[4].kind == patchy::SmartFilterKind::SurfaceBlur);
  CHECK((*mapped)[4].native_name == "Surface Blur...");
  CHECK((*mapped)[4].native_class_id == "surfaceBlur");
  CHECK((*mapped)[4].native_filter_id == 854U);
  CHECK((*mapped)[4].enabled);
  CHECK(std::abs((*mapped)[4].opacity - 0.8) < 0.000001);
  CHECK((*mapped)[4].blend_mode == patchy::BlendMode::Color);
  CHECK(std::abs(std::get<patchy::SurfaceBlurSmartFilter>(
                     (*mapped)[4].parameters)
                     .radius_pixels -
                 9.25) < 0.000001);
  CHECK(std::get<patchy::SurfaceBlurSmartFilter>(
            (*mapped)[4].parameters)
            .threshold == 31);
  CHECK((*mapped)[5].kind == patchy::SmartFilterKind::UnsharpMask);
  CHECK((*mapped)[5].native_name == "Unsharp Mask...");
  CHECK((*mapped)[5].native_class_id == "UnsM");
  CHECK((*mapped)[5].native_filter_id == 0x556e734dU);
  CHECK(std::abs((*mapped)[5].opacity - 0.6) < 0.000001);
  CHECK((*mapped)[5].blend_mode == patchy::BlendMode::Luminosity);
  const auto &mapped_unsharp =
      std::get<patchy::UnsharpMaskSmartFilter>((*mapped)[5].parameters);
  CHECK(std::abs(mapped_unsharp.amount_percent - 225.0) < 0.000001);
  CHECK(std::abs(mapped_unsharp.radius_pixels - 4.75) < 0.000001);
  CHECK(mapped_unsharp.threshold == 11);
  CHECK((*mapped)[6].kind == patchy::SmartFilterKind::MotionBlur);
  CHECK((*mapped)[6].native_name == "Motion Blur...");
  CHECK((*mapped)[6].native_class_id == "MtnB");
  CHECK((*mapped)[6].native_filter_id == 0x4d746e42U);
  CHECK(std::abs((*mapped)[6].opacity - 0.4) < 0.000001);
  CHECK((*mapped)[6].blend_mode == patchy::BlendMode::Lighten);
  const auto &mapped_motion =
      std::get<patchy::MotionBlurSmartFilter>((*mapped)[6].parameters);
  CHECK(mapped_motion.angle_degrees == -61);
  CHECK(mapped_motion.distance_pixels == 27);
  CHECK((*mapped)[7].kind == patchy::SmartFilterKind::Mosaic);
  CHECK((*mapped)[7].native_name == "Mosaic...");
  CHECK((*mapped)[7].native_class_id == "Msc ");
  CHECK((*mapped)[7].native_filter_id == 0x4d736320U);
  CHECK(std::abs((*mapped)[7].opacity - 0.7) < 0.000001);
  CHECK((*mapped)[7].blend_mode == patchy::BlendMode::Darken);
  CHECK(std::get<patchy::MosaicSmartFilter>((*mapped)[7].parameters)
            .cell_size_pixels == 12);
  CHECK((*mapped)[8].kind == patchy::SmartFilterKind::Emboss);
  CHECK((*mapped)[8].native_name == "Emboss...");
  CHECK((*mapped)[8].native_class_id == "Embs");
  CHECK((*mapped)[8].native_filter_id == 0x456d6273U);
  CHECK(std::abs((*mapped)[8].opacity - 0.9) < 0.000001);
  CHECK((*mapped)[8].blend_mode == patchy::BlendMode::HardLight);
  const auto &mapped_emboss =
      std::get<patchy::EmbossSmartFilter>((*mapped)[8].parameters);
  CHECK(mapped_emboss.angle_degrees == -22);
  CHECK(mapped_emboss.height_pixels == 24);
  CHECK(mapped_emboss.amount_percent == 450);
  CHECK((*mapped)[9].kind == patchy::SmartFilterKind::BoxBlur);
  CHECK((*mapped)[9].native_name == "Box Blur...");
  CHECK((*mapped)[9].native_class_id == "boxblur");
  CHECK((*mapped)[9].native_filter_id == 843U);
  CHECK(std::abs((*mapped)[9].opacity - 0.55) < 0.000001);
  CHECK((*mapped)[9].blend_mode == patchy::BlendMode::Lighten);
  CHECK(std::abs(
            std::get<patchy::BoxBlurSmartFilter>((*mapped)[9].parameters)
                .radius_pixels -
            9.0) < 0.000001);
  CHECK(!(*mapped)[10].enabled);
  CHECK(std::abs(
            std::get<patchy::GaussianBlurSmartFilter>((*mapped)[10].parameters)
                .radius_pixels -
            9.0) < 0.000001);

  auto mixed = recipe;
  mixed.entries.push_back(patchy::FilterRecipeEntry{
      registry.default_invocation("patchy.filters.sharpen"), false});
  CHECK(!patchy::smart_filter_entries_from_recipe(mixed, registry)
             .has_value());
  auto lens_mixed = recipe;
  lens_mixed.entries.push_back(patchy::FilterRecipeEntry{
      registry.default_invocation("patchy.filters.lens_blur"), true});
  CHECK(!patchy::smart_filter_entries_from_recipe(lens_mixed, registry)
             .has_value());
  const patchy::FilterRecipe iris_only{{patchy::FilterRecipeEntry{
      registry.default_invocation("patchy.filters.iris_blur"), true}}};
  CHECK(!patchy::smart_filter_entries_from_recipe(iris_only, registry)
             .has_value());
  auto wrong_schema = recipe;
  wrong_schema.entries.front().invocation.schema_version = 2U;
  CHECK(!patchy::smart_filter_entries_from_recipe(wrong_schema, registry)
             .has_value());
  auto malformed_dust = recipe;
  malformed_dust.entries[3].invocation.parameters["threshold"] = 23.0;
  CHECK(!patchy::smart_filter_entries_from_recipe(malformed_dust, registry)
             .has_value());
  auto malformed_surface = recipe;
  malformed_surface.entries[4].invocation.parameters["threshold"] = 31.0;
  CHECK(!patchy::smart_filter_entries_from_recipe(malformed_surface, registry)
             .has_value());
  auto malformed_unsharp = recipe;
  malformed_unsharp.entries[5].invocation.parameters["amount"] = 225.0;
  CHECK(!patchy::smart_filter_entries_from_recipe(malformed_unsharp, registry)
             .has_value());
  auto malformed_motion = recipe;
  malformed_motion.entries[6].invocation.parameters["distance"] = 27.0;
  CHECK(!patchy::smart_filter_entries_from_recipe(malformed_motion, registry)
             .has_value());
  auto malformed_mosaic = recipe;
  malformed_mosaic.entries[7].invocation.parameters["block_size"] = 12.0;
  CHECK(!patchy::smart_filter_entries_from_recipe(malformed_mosaic, registry)
             .has_value());
  // Photoshop's Emboss Amount minimum is 1; Patchy's catalog still allows 0,
  // which must reject the whole recipe rather than author an invalid value.
  auto zero_amount_emboss = recipe;
  zero_amount_emboss.entries[8].invocation.parameters["amount"] =
      std::int64_t{0};
  CHECK(!patchy::smart_filter_entries_from_recipe(zero_amount_emboss, registry)
             .has_value());
  auto malformed_box = recipe;
  malformed_box.entries[9].invocation.parameters["radius"] = 9.0;
  CHECK(!patchy::smart_filter_entries_from_recipe(malformed_box, registry)
             .has_value());
  CHECK(!patchy::smart_filter_entries_from_recipe({}, registry).has_value());
}

void filter_recipe_scales_supports_validates_and_skips_zero_opacity() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  auto box = registry.default_invocation("patchy.filters.box_blur",
                                         patchy::RgbColor{1, 2, 3},
                                         patchy::RgbColor{4, 5, 6});
  box.parameters["radius"] = std::int64_t{4};
  auto twirl = registry.default_invocation("patchy.filters.twirl",
                                           patchy::RgbColor{7, 8, 9},
                                           patchy::RgbColor{10, 11, 12});
  twirl.parameters["angle"] = std::int64_t{270};
  twirl.parameters["radius"] = std::int64_t{80};
  twirl.parameters["center_x"] = 25.5;
  twirl.parameters["center_y"] = 75.5;
  const patchy::FilterRecipe recipe{{
      patchy::FilterRecipeEntry{box, false, 0.25,
                                patchy::BlendMode::Multiply},
      patchy::FilterRecipeEntry{twirl, true, 0.75,
                                patchy::BlendMode::Screen},
  }};
  const auto scaled = registry.scale(recipe, 0.5);
  CHECK(scaled.has_value());
  CHECK(scaled->entries.size() == 2);
  CHECK(!scaled->entries[0].enabled);
  CHECK(scaled->entries[0].opacity == 0.25);
  CHECK(scaled->entries[0].blend_mode == patchy::BlendMode::Multiply);
  CHECK(std::get<std::int64_t>(
            scaled->entries[0].invocation.parameters.at("radius")) == 2);
  CHECK(scaled->entries[0].invocation.foreground.red == 1);
  CHECK(scaled->entries[0].invocation.background.blue == 6);
  CHECK(scaled->entries[1].enabled);
  CHECK(scaled->entries[1].opacity == 0.75);
  CHECK(scaled->entries[1].blend_mode == patchy::BlendMode::Screen);
  CHECK(std::get<std::int64_t>(
            scaled->entries[1].invocation.parameters.at("angle")) == 270);
  CHECK(std::get<std::int64_t>(
            scaled->entries[1].invocation.parameters.at("radius")) == 80);
  CHECK(std::get<double>(
            scaled->entries[1].invocation.parameters.at("center_x")) == 25.5);
  CHECK(std::get<double>(
            scaled->entries[1].invocation.parameters.at("center_y")) == 75.5);
  CHECK(scaled->entries[1].invocation.foreground.green == 8);
  CHECK(scaled->entries[1].invocation.background.red == 10);
  CHECK(!registry.scale(recipe, 0.0).has_value());

  auto gaussian = registry.default_invocation("patchy.filters.gaussian_blur");
  gaussian.parameters["radius"] = std::int64_t{3};
  const auto sharpen =
      registry.default_invocation("patchy.filters.sharpen");
  auto vignette = registry.default_invocation("patchy.filters.vignette");
  patchy::FilterRecipe supported{{
      patchy::FilterRecipeEntry{box},
      patchy::FilterRecipeEntry{gaussian},
      patchy::FilterRecipeEntry{sharpen},
      patchy::FilterRecipeEntry{vignette, false},
  }};
  // Box 4 + Gaussian 3 px (three radii of reach: 9) + Sharpen 1.
  CHECK(registry.translation_invariant_support(supported) == 14);
  supported.entries.back().enabled = true;
  supported.entries.back().opacity = 0.0;
  CHECK(registry.translation_invariant_support(supported) == 14);
  supported.entries.back().opacity = 1.0;
  CHECK(!registry.translation_invariant_support(supported).has_value());
  CHECK(registry.translation_invariant_support(patchy::FilterRecipe{}) == 0);

  patchy::FilterCatalogMetadata maximum_support_metadata;
  maximum_support_metadata.execute =
      [](const patchy::FilterRegistry&, const patchy::FilterInvocation&,
         patchy::PixelBuffer&, const patchy::FilterProgress*) {};
  maximum_support_metadata.translation_support =
      [](const patchy::FilterInvocation&) -> std::optional<int> {
    return std::numeric_limits<int>::max();
  };
  registry.register_filter(
      {"test.filters.maximum_support", "Maximum Support",
       [](patchy::PixelBuffer&) {}, std::move(maximum_support_metadata)});
  const auto maximum_support =
      registry.default_invocation("test.filters.maximum_support");
  const patchy::FilterRecipe overflowing{{
      patchy::FilterRecipeEntry{maximum_support},
      patchy::FilterRecipeEntry{maximum_support},
  }};
  CHECK(!registry.translation_invariant_support(overflowing).has_value());

  for (const auto opacity :
       {-0.01, 1.01, std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN()}) {
    const patchy::FilterRecipe invalid{
        {patchy::FilterRecipeEntry{box, true, opacity}}};
    CHECK(!registry.supports(invalid));
    CHECK(!registry.scale(invalid, 0.5).has_value());
    CHECK(!registry.translation_invariant_support(invalid).has_value());
  }
  const patchy::FilterRecipe pass_through{{patchy::FilterRecipeEntry{
      box, true, 1.0, patchy::BlendMode::PassThrough}}};
  CHECK(!registry.supports(pass_through));
  const patchy::FilterRecipe invalid_mode{{patchy::FilterRecipeEntry{
      box, true, 1.0, static_cast<patchy::BlendMode>(999)}}};
  CHECK(!registry.supports(invalid_mode));
  auto missing = box;
  missing.filter_id = "test.filters.missing";
  const patchy::FilterRecipe disabled_missing{
      {patchy::FilterRecipeEntry{missing, false}}};
  CHECK(!registry.supports(disabled_missing));
  CHECK(!registry.scale(disabled_missing, 0.5).has_value());

  int executions = 0;
  patchy::FilterCatalogMetadata counted_metadata;
  counted_metadata.execute =
      [&executions](const patchy::FilterRegistry&,
                    const patchy::FilterInvocation&, patchy::PixelBuffer& pixels,
                    const patchy::FilterProgress*) {
    ++executions;
    pixels.pixel(0, 0)[0] = 255;
  };
  counted_metadata.output_margin =
      [](const patchy::FilterInvocation&, std::int32_t,
         std::int32_t) { return 5; };
  counted_metadata.translation_support =
      [](const patchy::FilterInvocation&) -> std::optional<int> { return 2; };
  registry.register_filter({"test.filters.counted", "Counted",
                            [](patchy::PixelBuffer&) {},
                            std::move(counted_metadata)});
  const auto counted = registry.default_invocation("test.filters.counted");
  const patchy::FilterRecipe zero_opacity{
      {patchy::FilterRecipeEntry{counted, true, 0.0}}};
  auto source = solid_rgba(3, 2, 10, 20, 30, 255);
  const auto source_copy = source;
  int progress_calls = 0;
  const patchy::FilterProgress progress{
      [&progress_calls](int, int, patchy::FilterProgressStage) {
        ++progress_calls;
        return true;
      }};
  registry.apply(zero_opacity, source, &progress);
  CHECK(executions == 0);
  CHECK(progress_calls == 0);
  CHECK(std::equal(source.data().begin(), source.data().end(),
                   source_copy.data().begin()));
  const patchy::Rect source_bounds{13, 17, 3, 2};
  const auto rendered =
      registry.render(zero_opacity, source, source_bounds, true, &progress);
  CHECK(executions == 0);
  CHECK(progress_calls == 0);
  CHECK(rendered.bounds.x == source_bounds.x);
  CHECK(rendered.bounds.y == source_bounds.y);
  CHECK(rendered.bounds.width == source_bounds.width);
  CHECK(rendered.bounds.height == source_bounds.height);
  CHECK(std::equal(rendered.pixels.data().begin(),
                   rendered.pixels.data().end(), source.data().begin()));
}

void filter_recipe_order_and_bounds_match_explicit_execution() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  auto clouds = registry.default_invocation(
      "patchy.filters.clouds", patchy::RgbColor{240, 20, 10},
      patchy::RgbColor{5, 15, 230});
  auto box = registry.default_invocation("patchy.filters.box_blur");
  box.parameters["radius"] = std::int64_t{2};
  const auto source = solid_rgba(9, 7, 30, 70, 110, 200);
  const patchy::Rect bounds{40, 60, 9, 7};

  const auto first = registry.render(clouds, source, bounds);
  const auto explicit_result =
      registry.render(box, first.pixels, first.bounds);
  const patchy::FilterRecipe ordered{{patchy::FilterRecipeEntry{clouds},
                                      patchy::FilterRecipeEntry{box}}};
  const auto recipe_result = registry.render(ordered, source, bounds);
  CHECK(recipe_result.bounds.x == explicit_result.bounds.x);
  CHECK(recipe_result.bounds.y == explicit_result.bounds.y);
  CHECK(recipe_result.bounds.width == explicit_result.bounds.width);
  CHECK(recipe_result.bounds.height == explicit_result.bounds.height);
  CHECK(recipe_result.bounds.x == bounds.x - 2);
  CHECK(recipe_result.bounds.y == bounds.y - 2);
  CHECK(recipe_result.bounds.width == bounds.width + 4);
  CHECK(recipe_result.bounds.height == bounds.height + 4);
  CHECK(recipe_result.pixels.format() == explicit_result.pixels.format());
  CHECK(recipe_result.pixels.width() == explicit_result.pixels.width());
  CHECK(recipe_result.pixels.height() == explicit_result.pixels.height());
  CHECK(std::equal(recipe_result.pixels.data().begin(),
                   recipe_result.pixels.data().end(),
                   explicit_result.pixels.data().begin()));

  const patchy::FilterRecipe reversed{{patchy::FilterRecipeEntry{box},
                                       patchy::FilterRecipeEntry{clouds}}};
  const auto reversed_result = registry.render(reversed, source, bounds);
  CHECK(reversed_result.bounds.x == recipe_result.bounds.x);
  CHECK(reversed_result.bounds.y == recipe_result.bounds.y);
  CHECK(reversed_result.pixels.width() == recipe_result.pixels.width());
  CHECK(!std::equal(reversed_result.pixels.data().begin(),
                    reversed_result.pixels.data().end(),
                    recipe_result.pixels.data().begin()));
}

void filter_recipe_render_trace_records_every_entry_input_bounds() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  auto gaussian_two =
      registry.default_invocation("patchy.filters.gaussian_blur");
  gaussian_two.parameters["radius"] = std::int64_t{2};
  auto gaussian_six = gaussian_two;
  gaussian_six.parameters["radius"] = std::int64_t{6};
  auto gaussian_nine = gaussian_two;
  gaussian_nine.parameters["radius"] = std::int64_t{9};
  auto twirl = registry.default_invocation("patchy.filters.twirl");
  twirl.parameters["angle"] = std::int64_t{210};
  twirl.parameters["radius"] = std::int64_t{80};
  twirl.parameters["center_x"] = 35.0;
  twirl.parameters["center_y"] = 60.0;
  auto gaussian_three = gaussian_two;
  gaussian_three.parameters["radius"] = std::int64_t{3};

  const patchy::FilterRecipe recipe{{
      patchy::FilterRecipeEntry{gaussian_two},
      patchy::FilterRecipeEntry{gaussian_six, false},
      patchy::FilterRecipeEntry{gaussian_nine, true, 0.0},
      patchy::FilterRecipeEntry{twirl},
      patchy::FilterRecipeEntry{gaussian_three},
  }};
  const auto source = solid_rgba(17, 13, 45, 95, 155, 255);
  const patchy::Rect bounds{70, 90, source.width(), source.height()};
  patchy::FilterRecipeRenderTrace trace;
  const auto rendered =
      registry.render(recipe, source, bounds, true, nullptr, &trace);
  CHECK(trace.entry_input_bounds.size() == recipe.entries.size());

  const auto same_rect = [](patchy::Rect left, patchy::Rect right) {
    return left.x == right.x && left.y == right.y &&
           left.width == right.width && left.height == right.height;
  };
  patchy::FilterRenderResult expected{source, bounds};
  for (std::size_t index = 0; index < recipe.entries.size(); ++index) {
    CHECK(same_rect(trace.entry_input_bounds[index], expected.bounds));
    const auto& entry = recipe.entries[index];
    if (entry.enabled && entry.opacity > 0.0) {
      expected = registry.render(entry.invocation, expected.pixels,
                                 expected.bounds);
    }
  }
  CHECK(same_rect(rendered.bounds, expected.bounds));
  CHECK(rendered.pixels.format() == expected.pixels.format());
  CHECK(rendered.pixels.width() == expected.pixels.width());
  CHECK(rendered.pixels.height() == expected.pixels.height());
  CHECK(std::equal(rendered.pixels.data().begin(),
                   rendered.pixels.data().end(),
                   expected.pixels.data().begin()));
}

void filter_recipe_expansion_keeps_fully_transparent_bounds_stable() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  patchy::PixelBuffer transparent(7, 5, patchy::PixelFormat::rgba8());
  transparent.clear(0);
  const patchy::Rect bounds{30, 40, 7, 5};
  auto box = registry.default_invocation("patchy.filters.box_blur");
  box.parameters["radius"] = std::int64_t{3};

  const auto single = registry.render(box, transparent, bounds);
  CHECK(single.bounds.x == bounds.x);
  CHECK(single.bounds.y == bounds.y);
  CHECK(single.bounds.width == bounds.width);
  CHECK(single.bounds.height == bounds.height);
  CHECK(single.pixels.width() == transparent.width());
  CHECK(single.pixels.height() == transparent.height());
  CHECK(std::equal(single.pixels.data().begin(), single.pixels.data().end(),
                   transparent.data().begin()));

  const patchy::FilterRecipe repeated{{patchy::FilterRecipeEntry{box},
                                       patchy::FilterRecipeEntry{box}}};
  const auto stacked = registry.render(repeated, transparent, bounds);
  CHECK(stacked.bounds.x == bounds.x);
  CHECK(stacked.bounds.y == bounds.y);
  CHECK(stacked.bounds.width == bounds.width);
  CHECK(stacked.bounds.height == bounds.height);
  CHECK(stacked.pixels.width() == transparent.width());
  CHECK(stacked.pixels.height() == transparent.height());
  CHECK(std::equal(stacked.pixels.data().begin(), stacked.pixels.data().end(),
                   transparent.data().begin()));

  // Recipe opacity uses a deterministic 16-bit fixed-point weight. A positive
  // value that quantizes to zero must also retain the input bounds; otherwise
  // an invisible blur would still grow the layer and create a no-op undo.
  const auto opaque = solid_rgba(7, 5, 35, 85, 145, 255);
  const patchy::FilterRecipe microscopic{{patchy::FilterRecipeEntry{
      box, true, 0.25 / 65535.0, patchy::BlendMode::Normal}}};
  const auto microscopic_result =
      registry.render(microscopic, opaque, bounds);
  CHECK(microscopic_result.bounds.x == bounds.x);
  CHECK(microscopic_result.bounds.y == bounds.y);
  CHECK(microscopic_result.bounds.width == bounds.width);
  CHECK(microscopic_result.bounds.height == bounds.height);
  CHECK(std::equal(microscopic_result.pixels.data().begin(),
                   microscopic_result.pixels.data().end(),
                   opaque.data().begin()));
}

void liquify_mesh_is_deterministic_and_reconstructable() {
  patchy::LiquifyMesh mesh(65, 65);
  CHECK(mesh.is_identity());
  mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 18.0, 32.0,
                    44.0, 32.0, 42.0, 100.0, 70.0);
  CHECK(!mesh.is_identity());
  const auto warped = mesh.displacement_at(40.0, 32.0);
  CHECK(warped[0] < -1.0);
  CHECK(std::abs(warped[1]) < 0.5);

  mesh.apply_stroke(patchy::LiquifyTool::Reconstruct, 40.0, 32.0,
                    40.0, 32.0, 42.0, 100.0, 100.0);
  const auto reconstructed = mesh.displacement_at(40.0, 32.0);
  CHECK(std::abs(reconstructed[0]) < std::abs(warped[0]));

  mesh.reset();
  CHECK(mesh.is_identity());
  CHECK(mesh.freeze_strength_at(32.0, 32.0) == 0.0);

  patchy::LiquifyMesh clockwise(65, 65);
  patchy::LiquifyMesh counterclockwise(65, 65);
  clockwise.apply_stroke(patchy::LiquifyTool::TwirlClockwise, 32.0, 32.0,
                         32.0, 32.0, 50.0, 100.0, 100.0);
  counterclockwise.apply_stroke(
      patchy::LiquifyTool::TwirlCounterClockwise, 32.0, 32.0, 32.0, 32.0,
      50.0, 100.0, 100.0);
  const auto clockwise_offset = clockwise.displacement_at(48.0, 32.0);
  const auto counterclockwise_offset =
      counterclockwise.displacement_at(48.0, 32.0);
  CHECK(clockwise_offset[1] * counterclockwise_offset[1] < 0.0);
}

void liquify_freeze_mask_protects_the_deformation_field() {
  patchy::LiquifyMesh unprotected(65, 65);
  unprotected.apply_stroke(patchy::LiquifyTool::ForwardWarp, 20.0, 32.0,
                           42.0, 32.0, 50.0, 100.0, 100.0);
  const auto unprotected_offset =
      std::abs(unprotected.displacement_at(34.0, 32.0)[0]);

  patchy::LiquifyMesh protected_mesh(65, 65);
  protected_mesh.apply_stroke(patchy::LiquifyTool::FreezeMask, 34.0, 32.0,
                              34.0, 32.0, 50.0, 100.0, 100.0);
  CHECK(protected_mesh.freeze_strength_at(34.0, 32.0) > 0.5);
  protected_mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 20.0, 32.0,
                              42.0, 32.0, 50.0, 100.0, 100.0);
  const auto protected_offset =
      std::abs(protected_mesh.displacement_at(34.0, 32.0)[0]);
  CHECK(protected_offset < unprotected_offset * 0.5);

  protected_mesh.apply_stroke(patchy::LiquifyTool::ThawMask, 34.0, 32.0,
                              34.0, 32.0, 50.0, 100.0, 100.0);
  CHECK(protected_mesh.freeze_strength_at(34.0, 32.0) < 0.2);
}

void liquify_render_preserves_identity_and_scales_the_field() {
  patchy::PixelBuffer source(65, 49, patchy::PixelFormat::rgba8());
  for (int y = 0; y < source.height(); ++y) {
    for (int x = 0; x < source.width(); ++x) {
      auto* pixel = source.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(x * 255 / (source.width() - 1));
      pixel[1] = static_cast<std::uint8_t>(y * 255 / (source.height() - 1));
      pixel[2] = static_cast<std::uint8_t>((x * 11 + y * 17) % 256);
      pixel[3] = static_cast<std::uint8_t>(80 + (x * 7 + y * 13) % 176);
    }
  }

  patchy::LiquifyMesh proxy_mesh(33, 25);
  const auto identity = proxy_mesh.render(source);
  CHECK(identity.has_value());
  CHECK(identity->format() == source.format());
  CHECK(std::equal(identity->data().begin(), identity->data().end(),
                   source.data().begin()));

  proxy_mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 8.0, 12.0,
                          24.0, 12.0, 22.0, 100.0, 80.0);
  int last_progress = -1;
  const auto warped = proxy_mesh.render(
      source, [&](int completed, int total) {
        CHECK(total == source.height());
        CHECK(completed >= last_progress);
        last_progress = completed;
        return true;
      });
  CHECK(warped.has_value());
  CHECK(last_progress == source.height());
  CHECK(!std::equal(warped->data().begin(), warped->data().end(),
                    source.data().begin()));
  CHECK(warped->pixel(36, 24)[0] < source.pixel(36, 24)[0]);

  const auto cancelled = proxy_mesh.render(
      source, [](int completed, int) { return completed < 10; });
  CHECK(!cancelled.has_value());
}

// GitHub issue 296 made the mesh update and the render faster; neither may change a
// byte. Every tool runs on proxy-sized meshes (one with the 129-node cap) and the
// field renders onto RGBA (varied and zero alpha), RGB, a scaled layer and a one-pixel
// axis. The digests were recorded from the renderer before the speedup.
void liquify_strokes_and_render_are_pinned() {
  const auto make_source = [](int width, int height, int channels) {
    patchy::PixelBuffer source(width, height,
                               channels == 4 ? patchy::PixelFormat::rgba8() : patchy::PixelFormat::rgb8());
    std::uint64_t seed = 0x243F6A8885A308D3ULL;
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        seed += 0x9E3779B97F4A7C15ULL;
        auto z = seed;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= z >> 31;
        auto* pixel = source.pixel(x, y);
        pixel[0] = static_cast<std::uint8_t>(x * 255 / std::max(1, width - 1) ^ (z & 15U));
        pixel[1] = static_cast<std::uint8_t>(y * 255 / std::max(1, height - 1) ^ ((z >> 8) & 15U));
        pixel[2] = static_cast<std::uint8_t>(z >> 16);
        if (channels == 4) {
          // Every fourth band fully transparent, the rest partially or fully opaque.
          pixel[3] = ((x / 7 + y / 5) % 4 == 0) ? std::uint8_t{0} : static_cast<std::uint8_t>(z >> 24 | 0x20U);
        }
      }
    }
    return source;
  };
  const auto stroke_all_tools = [](patchy::LiquifyMesh& mesh) {
    const double w = mesh.width();
    const double h = mesh.height();
    const double s = std::min(w, h);
    using patchy::LiquifyTool;
    mesh.apply_stroke(LiquifyTool::ForwardWarp, 0.2 * w, 0.3 * h, 0.7 * w, 0.45 * h, 0.3 * s, 60, 50);
    mesh.apply_stroke(LiquifyTool::ForwardWarp, 0.9 * w, 0.9 * h, 0.6 * w, 0.2 * h, 0.12 * s, 100, 10);
    mesh.apply_stroke(LiquifyTool::FreezeMask, 0.3 * w, 0.7 * h, 0.5 * w, 0.75 * h, 0.2 * s, 70, 90);
    mesh.apply_stroke(LiquifyTool::TwirlClockwise, 0.4 * w, 0.6 * h, 0.42 * w, 0.62 * h, 0.5 * s, 80, 50);
    mesh.apply_stroke(LiquifyTool::TwirlCounterClockwise, 0.7 * w, 0.3 * h, 0.7 * w, 0.3 * h, 0.25 * s, 40, 70);
    mesh.apply_stroke(LiquifyTool::Pucker, 0.25 * w, 0.25 * h, 0.3 * w, 0.2 * h, 0.35 * s, 90, 30);
    mesh.apply_stroke(LiquifyTool::Bloat, 0.8 * w, 0.6 * h, 0.75 * w, 0.65 * h, 0.3 * s, 55, 100);
    mesh.apply_stroke(LiquifyTool::Smooth, 0.1 * w, 0.5 * h, 0.9 * w, 0.5 * h, 0.4 * s, 75, 50);
    mesh.apply_stroke(LiquifyTool::ThawMask, 0.35 * w, 0.7 * h, 0.4 * w, 0.72 * h, 0.1 * s, 100, 100);
    mesh.apply_stroke(LiquifyTool::ForwardWarp, 0.3 * w, 0.75 * h, 0.55 * w, 0.6 * h, 0.4 * s, 100, 100);
    mesh.apply_stroke(LiquifyTool::Reconstruct, 0.6 * w, 0.35 * h, 0.65 * w, 0.4 * h, 0.2 * s, 50, 50);
    // A brush larger than the mesh and one dab hanging off its edge.
    mesh.apply_stroke(LiquifyTool::ForwardWarp, -0.1 * w, 0.5 * h, 0.05 * w, 0.52 * h, 2.5 * s, 30, 60);
  };
  const auto digest = [](const std::optional<patchy::PixelBuffer>& pixels) -> std::uint64_t {
    CHECK(pixels.has_value());
    return pixels ? patchy::test::fnv1a_hash_bytes(pixels->data()) : 0U;
  };
  // Every digest is printed on a mismatch before the test fails, so a deliberate
  // change can re-pin them all from one run.
  bool all_match = true;
  const auto expect = [&all_match](const char* name, std::uint64_t actual, std::uint64_t expected) {
    if (actual != expected) {
      std::cout << "liquify pin " << name << ": 0x" << std::hex << actual << std::dec << "ULL\n";
      all_match = false;
    }
  };

  patchy::LiquifyMesh proxy(180, 135);
  stroke_all_tools(proxy);
  std::uint64_t field = 0xcbf29ce484222325ULL;
  for (int y = 0; y < proxy.height(); y += 3) {
    for (int x = 0; x < proxy.width(); x += 3) {
      const auto [dx, dy] = proxy.displacement_at(x, y);
      for (const auto value : {std::llround(dx * 256.0), std::llround(dy * 256.0),
                               std::llround(proxy.freeze_strength_at(x, y) * 1e6)}) {
        field = (field ^ static_cast<std::uint64_t>(value)) * 0x100000001b3ULL;
      }
    }
  }
  expect("field", field, 0xa0159009d6250713ULL);
  expect("proxy_rgba", digest(proxy.render(make_source(180, 135, 4))), 0x2b1e10f91a4db272ULL);
  expect("proxy_rgb", digest(proxy.render(make_source(180, 135, 3))), 0xa061797365f31db7ULL);
  expect("scaled_rgba", digest(proxy.render(make_source(437, 301, 4))), 0xa5af3867a71c23a9ULL);
  expect("thin_rgba", digest(proxy.render(make_source(1, 57, 4))), 0xff7125d44c1f8d3eULL);

  // More than 129 nodes per axis would be needed: the grid is capped and its spacing
  // is no longer 8 px.
  patchy::LiquifyMesh capped(1100, 820);
  CHECK(capped.columns() == 129 && capped.rows() == 104);
  stroke_all_tools(capped);
  expect("capped_rgba", digest(capped.render(make_source(1100, 820, 4))), 0xa86941d5b87a0faeULL);
  expect("capped_rgb_downscaled", digest(capped.render(make_source(613, 409, 3))), 0xcb7d1077ba671e4eULL);
  CHECK(all_match);
}

// Reconstruct by an amount (GitHub #296 follow-up): every node's displacement moves that
// share of the way back to identity, frozen nodes keep their share of protection, and
// 0 and 100 percent are no change and a full reconstruction of unfrozen nodes.
void liquify_reconstruct_by_amount_respects_freeze() {
  patchy::LiquifyMesh mesh(96, 72);
  mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 10.0, 36.0, 86.0, 36.0, 60.0, 100.0, 100.0);
  for (int pass = 0; pass < 5; ++pass) {
    // Repeated dabs saturate the freeze mask for every node within 20 px of x = 70.
    mesh.apply_stroke(patchy::LiquifyTool::FreezeMask, 70.0, 36.0, 70.0, 36.0, 60.0, 100.0, 100.0);
  }
  const auto [free_x, free_y] = mesh.displacement_at(30.0, 36.0);
  const auto [frozen_x, frozen_y] = mesh.displacement_at(70.0, 36.0);
  CHECK(std::abs(free_x) > 1.0 && std::abs(frozen_x) > 1.0);
  CHECK(mesh.freeze_strength_at(70.0, 36.0) == 1.0);

  auto none = mesh;
  none.reconstruct(0.0);
  CHECK(none.displacement_at(30.0, 36.0) == mesh.displacement_at(30.0, 36.0));

  auto half = mesh;
  half.reconstruct(50.0);
  const auto halved = half.displacement_at(30.0, 36.0)[0];
  CHECK(std::abs(halved - free_x * 0.5) <= 2.0 / 256.0);
  CHECK(half.displacement_at(70.0, 36.0)[0] == frozen_x);

  auto full = mesh;
  full.reconstruct(100.0);
  CHECK(full.displacement_at(30.0, 36.0)[0] == 0.0 && full.displacement_at(30.0, 36.0)[1] == 0.0);
  CHECK(full.displacement_at(70.0, 36.0)[0] == frozen_x);
  CHECK(full.freeze_strength_at(70.0, 36.0) == 1.0);
  (void)free_y;
  (void)frozen_y;
}

// GitHub issue 867: the workspace zooms into a large layer, so the grid has to be fine
// enough for a small brush there. On the grid the workspace used to edit (the 720 px
// proxy, a node every 8 px: about 44 px of a 4000 px layer) a 5 px brush between nodes
// does nothing; on a grid with a node every three layer pixels (the workspace's) it
// always moves the nodes under it, and only those.
patchy::PixelBuffer liquify_noise_source(int width, int height, int channels = 4) {
  patchy::PixelBuffer source(width, height,
                             channels == 4 ? patchy::PixelFormat::rgba8() : patchy::PixelFormat::rgb8());
  std::uint64_t seed = 0x1234567887654321ULL;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      seed += 0x9E3779B97F4A7C15ULL;
      auto z = seed;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
      z ^= z >> 31;
      auto* pixel = source.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(z);
      pixel[1] = static_cast<std::uint8_t>(z >> 8);
      pixel[2] = static_cast<std::uint8_t>(z >> 16);
      if (channels == 4) {
        pixel[3] = ((x / 9 + y / 7) % 5 == 0) ? std::uint8_t{0} : static_cast<std::uint8_t>(z >> 24 | 0x10U);
      }
    }
  }
  return source;
}

std::uint64_t liquify_field_digest(const patchy::LiquifyMesh& mesh, int step) {
  std::uint64_t digest = 0xcbf29ce484222325ULL;
  for (int y = 0; y < mesh.height(); y += step) {
    for (int x = 0; x < mesh.width(); x += step) {
      const auto [dx, dy] = mesh.displacement_at(x, y);
      for (const auto value : {std::llround(dx * 256.0), std::llround(dy * 256.0),
                               std::llround(mesh.freeze_strength_at(x, y) * 255.0)}) {
        digest = (digest ^ static_cast<std::uint64_t>(value)) * 0x100000001b3ULL;
      }
    }
  }
  return digest;
}

void liquify_fine_grid_gives_a_small_brush_an_effect() {
  // A 5 px brush on a 4000 px layer is under one proxy pixel wide on the old grid.
  patchy::LiquifyMesh coarse(720, 540);
  const double to_proxy = 720.0 / 4000.0;
  coarse.apply_stroke(patchy::LiquifyTool::ForwardWarp, 1019.0 * to_proxy, 1021.0 * to_proxy, 1031.0 * to_proxy,
                      1021.0 * to_proxy, 5.0 * to_proxy, 100.0, 100.0);
  CHECK(coarse.is_identity());

  patchy::LiquifyMesh fine(4000, 3000, 2049, 3);
  CHECK(fine.columns() == 1335 && fine.rows() == 1001);
  // Wherever the stroke starts relative to the nodes, it moves what is under it.
  for (const double offset : {0.0, 0.5, 1.0, 1.5, 2.0, 2.5}) {
    patchy::LiquifyMesh mesh(4000, 3000, 2049, 3);
    const double y = 1021.0 + offset;
    mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 1019.0 + offset, y, 1031.0 + offset, y, 5.0, 100.0, 100.0);
    CHECK(!mesh.is_identity());
    double strongest = 0.0;
    for (int x = 1015; x <= 1035; ++x) {
      for (int dy = -2; dy <= 2; ++dy) {
        strongest = std::max(strongest, std::abs(mesh.displacement_at(x, std::lround(y) + dy)[0]));
      }
    }
    CHECK(strongest > 0.25);
    // A brush this small reaches nothing 12 px away.
    CHECK(mesh.displacement_at(1025.0, y + 12.0)[0] == 0.0);
    CHECK(mesh.displacement_at(1005.0, y)[0] == 0.0);
  }

  // The largest brush on the fine grid runs its dabs in row strips: a Pucker dab at the
  // center of a symmetric mesh stays point-symmetric, whichever strip a row fell in.
  patchy::LiquifyMesh wide(1601, 1601, 2049, 2);
  wide.apply_stroke(patchy::LiquifyTool::Pucker, 800.0, 800.0, 800.0, 800.0, 1500.0, 100.0, 100.0);
  int compared = 0;
  for (int dy = -700; dy <= 700; dy += 100) {
    for (int dx = -700; dx <= 700; dx += 100) {
      const auto here = wide.displacement_at(800.0 + dx, 800.0 + dy);
      const auto there = wide.displacement_at(800.0 - dx, 800.0 - dy);
      CHECK(std::abs(here[0] + there[0]) <= 2.0 / 256.0);
      CHECK(std::abs(here[1] + there[1]) <= 2.0 / 256.0);
      compared += (here[0] != 0.0 || here[1] != 0.0) ? 1 : 0;
    }
  }
  CHECK(compared > 100);
}

// The workspace's sharp view renders only the part of the layer it shows. That part is the
// same bytes Apply's full render has there, on the default grid and on a fine one, RGBA
// and RGB, from a strip thin enough to stay on the calling thread to one large enough for
// the parallel strips, and clipped at the layer's edges.
void liquify_region_render_matches_the_full_render() {
  const auto stroke = [](patchy::LiquifyMesh& mesh) {
    const double w = mesh.width();
    const double h = mesh.height();
    using patchy::LiquifyTool;
    mesh.apply_stroke(LiquifyTool::ForwardWarp, 0.2 * w, 0.3 * h, 0.7 * w, 0.45 * h, 0.3 * h, 60, 50);
    mesh.apply_stroke(LiquifyTool::TwirlClockwise, 0.4 * w, 0.6 * h, 0.42 * w, 0.62 * h, 0.5 * h, 80, 50);
    mesh.apply_stroke(LiquifyTool::Bloat, 0.8 * w, 0.6 * h, 0.75 * w, 0.65 * h, 0.3 * h, 55, 100);
    mesh.apply_stroke(LiquifyTool::ForwardWarp, 0.31 * w, 0.52 * h, 0.33 * w, 0.52 * h, 6.0, 100, 100);
    mesh.apply_stroke(LiquifyTool::ForwardWarp, -0.1 * w, 0.5 * h, 0.05 * w, 0.52 * h, 2.5 * h, 30, 60);
  };
  struct Case {
    patchy::LiquifyMesh mesh;
    patchy::PixelBuffer source;
  };
  std::vector<Case> cases;
  cases.push_back({patchy::LiquifyMesh(1100, 820), liquify_noise_source(1100, 820, 4)});
  cases.push_back({patchy::LiquifyMesh(1100, 820, 2049, 2, 6), liquify_noise_source(1100, 820, 4)});
  cases.push_back({patchy::LiquifyMesh(1100, 820, 2049, 2, 6), liquify_noise_source(613, 409, 3)});
  cases.push_back({patchy::LiquifyMesh(180, 135), liquify_noise_source(437, 301, 4)});
  for (auto& [mesh, source] : cases) {
    stroke(mesh);
    const auto full = mesh.render(source);
    CHECK(full.has_value());
    if (!full.has_value()) {
      continue;
    }
    const int w = source.width();
    const int h = source.height();
    const std::size_t channels = source.format().channels;
    for (const auto& region : {patchy::Rect{0, 0, w, h}, patchy::Rect{w / 3, h / 4, 97, 61}, patchy::Rect{0, h - 9, w, 9},
                               patchy::Rect{w - 5, 0, 5, h}, patchy::Rect{7, 3, w - 20, h - 11},
                               patchy::Rect{-40, -30, 100, 90}, patchy::Rect{w - 50, h - 40, 500, 400}}) {
      const auto part = mesh.render_region(source, region);
      CHECK(part.has_value());
      if (!part.has_value()) {
        continue;
      }
      const int x0 = std::clamp(region.x, 0, w);
      const int y0 = std::clamp(region.y, 0, h);
      const int x1 = std::clamp(region.x + region.width, 0, w);
      const int y1 = std::clamp(region.y + region.height, 0, h);
      CHECK(part->width() == x1 - x0 && part->height() == y1 - y0);
      CHECK(part->format() == source.format());
      bool same = part->width() == x1 - x0 && part->height() == y1 - y0;
      for (int y = y0; same && y < y1; ++y) {
        const auto expected = full->row(y).subspan(static_cast<std::size_t>(x0) * channels,
                                                   static_cast<std::size_t>(x1 - x0) * channels);
        const auto actual = part->row(y - y0);
        same = std::equal(expected.begin(), expected.end(), actual.begin());
      }
      CHECK(same);
    }
    // A region off the layer is empty, not an error.
    const auto outside = mesh.render_region(source, patchy::Rect{w + 10, 0, 20, 20});
    CHECK(outside.has_value() && outside->empty());
    // Progress counts the region's rows and can cancel.
    int last = -1;
    const auto counted = mesh.render_region(source, patchy::Rect{4, 10, 50, 40}, [&](int completed, int total) {
      CHECK(total == 40);
      CHECK(completed >= last);
      last = completed;
      return true;
    });
    CHECK(counted.has_value() && last == 40);
    CHECK(!mesh.render_region(source, patchy::Rect{4, 10, 50, 40}, [](int, int) { return false; }).has_value());
  }
}

// The workspace's undo steps hold only the node tiles a stroke reached: a stroke on a
// fine grid costs kilobytes where a copy of the field is megabytes. Swapping a patch back
// is the undo and swapping again the redo, for displacement and freeze alike.
void liquify_patches_undo_and_redo_only_the_touched_tiles() {
  patchy::LiquifyMesh mesh(2000, 1500, 2049, 2);
  const auto untouched = liquify_field_digest(mesh, 7);
  const auto whole_bytes = mesh.whole_patch().byte_size();
  CHECK(whole_bytes >= static_cast<std::size_t>(mesh.columns()) * mesh.rows() * 9U);

  patchy::LiquifyMeshPatch warp;
  CHECK(warp.empty() && warp.byte_size() == 0U);
  mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 400.0, 300.0, 460.0, 310.0, 40.0, 100.0, 80.0, &warp);
  const auto warped = liquify_field_digest(mesh, 7);
  CHECK(warped != untouched);
  CHECK(!warp.empty());
  CHECK(warp.byte_size() < whole_bytes / 50U);
  CHECK(warp.byte_size() < std::size_t{128} << 10);

  // A second stroke in its own patch, with a freeze, over part of the first.
  patchy::LiquifyMeshPatch freeze;
  mesh.apply_stroke(patchy::LiquifyTool::FreezeMask, 430.0, 300.0, 520.0, 330.0, 60.0, 100.0, 100.0, &freeze);
  mesh.apply_stroke(patchy::LiquifyTool::Bloat, 520.0, 330.0, 520.0, 330.0, 90.0, 100.0, 100.0, &freeze);
  const auto frozen = liquify_field_digest(mesh, 7);
  CHECK(frozen != warped);
  CHECK(mesh.has_frozen_nodes());

  mesh.swap_patch(freeze);  // undo
  CHECK(liquify_field_digest(mesh, 7) == warped);
  CHECK(!mesh.has_frozen_nodes());
  mesh.swap_patch(warp);  // undo
  CHECK(liquify_field_digest(mesh, 7) == untouched);
  CHECK(mesh.is_identity());
  mesh.swap_patch(warp);  // redo
  CHECK(liquify_field_digest(mesh, 7) == warped);
  mesh.swap_patch(freeze);  // redo
  CHECK(liquify_field_digest(mesh, 7) == frozen);
  CHECK(mesh.has_frozen_nodes());

  // A stroke wholly off the mesh reaches no tile.
  patchy::LiquifyMeshPatch nothing;
  mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, -500.0, -500.0, -480.0, -500.0, 40.0, 100.0, 100.0, &nothing);
  CHECK(nothing.empty());
  CHECK(liquify_field_digest(mesh, 7) == frozen);

  // A whole-field step (Restore All, Reconstruct...) is every tile.
  auto whole = mesh.whole_patch();
  mesh.reset();
  CHECK(mesh.is_identity() && !mesh.has_frozen_nodes());
  mesh.swap_patch(whole);
  CHECK(liquify_field_digest(mesh, 7) == frozen);
  mesh.swap_patch(whole);
  CHECK(mesh.is_identity());

  // A patch of another grid changes nothing.
  patchy::LiquifyMesh other(640, 480);
  other.apply_stroke(patchy::LiquifyTool::ForwardWarp, 100.0, 100.0, 160.0, 110.0, 40.0, 100.0, 80.0);
  auto foreign = other.whole_patch();
  mesh.swap_patch(foreign);
  CHECK(mesh.is_identity());
}

// The freeze overlay of the visible region is freeze_strength_at for each of its pixels,
// at the mesh's own size and for a reduced or enlarged target.
void liquify_freeze_mask_region_matches_freeze_strength() {
  patchy::LiquifyMesh mesh(900, 700, 2049, 2);
  std::vector<std::uint8_t> clear(40U * 30U, std::uint8_t{7});
  mesh.freeze_mask_region(900, 700, patchy::Rect{100, 100, 40, 30}, clear.data(), 40U);
  CHECK(std::all_of(clear.begin(), clear.end(), [](std::uint8_t value) { return value == 0U; }));

  mesh.apply_stroke(patchy::LiquifyTool::FreezeMask, 300.0, 250.0, 420.0, 300.0, 90.0, 80.0, 60.0);
  mesh.apply_stroke(patchy::LiquifyTool::FreezeMask, 880.0, 690.0, 895.0, 698.0, 60.0, 100.0, 100.0);
  for (const auto& [target_width, target_height] : {std::pair{900, 700}, std::pair{450, 350}, std::pair{1800, 1400}}) {
    const double sx = static_cast<double>(target_width) / 900.0;
    const double sy = static_cast<double>(target_height) / 700.0;
    for (const auto& region :
         {patchy::Rect{static_cast<int>(240 * sx), static_cast<int>(190 * sy), 150, 120},
          patchy::Rect{target_width - 60, target_height - 50, 60, 50}, patchy::Rect{0, 0, 33, 21}}) {
      const auto stride = static_cast<std::size_t>(region.width) + 3U;
      std::vector<std::uint8_t> mask(stride * static_cast<std::size_t>(region.height), std::uint8_t{9});
      mesh.freeze_mask_region(target_width, target_height, region, mask.data(), stride);
      int worst = 0;
      int set = 0;
      for (int y = 0; y < region.height; ++y) {
        for (int x = 0; x < region.width; ++x) {
          const double mesh_x = target_width <= 1 ? 0.0 : (region.x + x) * 899.0 / (target_width - 1);
          const double mesh_y = target_height <= 1 ? 0.0 : (region.y + y) * 699.0 / (target_height - 1);
          const int expected = static_cast<int>(std::lround(mesh.freeze_strength_at(mesh_x, mesh_y) * 255.0));
          const int actual = mask[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)];
          worst = std::max(worst, std::abs(expected - actual));
          set += actual != 0 ? 1 : 0;
        }
        // The bytes past the region's width are not written.
        CHECK(mask[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(region.width)] == 9U);
      }
      // The same weights; a coordinate that is not exact in doubles may round the other way.
      CHECK(worst <= (target_width == 900 ? 0 : 1));
      if (region.x != 0) {
        CHECK(set > 100);
      }
    }
  }
}

// Smooth averages a node with its neighbors, so on a finer grid the same dab would spread
// a field over a shorter distance. A reach makes it look that many nodes away (the far
// four and the near four), which keeps the brush as strong as on the coarse grid.
void liquify_smooth_reach_keeps_the_brush_strength_on_a_fine_grid() {
  const auto remaining = [](int spacing, int reach) {
    patchy::LiquifyMesh mesh(800, 600, 2049, spacing, reach);
    mesh.apply_stroke(patchy::LiquifyTool::ForwardWarp, 380.0, 300.0, 420.0, 300.0, 60.0, 100.0, 100.0);
    const double before = std::abs(mesh.displacement_at(410.0, 300.0)[0]);
    CHECK(before > 5.0);
    for (int pass = 0; pass < 12; ++pass) {
      mesh.apply_stroke(patchy::LiquifyTool::Smooth, 400.0, 300.0, 400.0, 300.0, 200.0, 100.0, 100.0);
    }
    return std::abs(mesh.displacement_at(410.0, 300.0)[0]) / before;
  };
  const double coarse = remaining(8, 1);
  const double fine_near_only = remaining(2, 1);
  const double fine_with_reach = remaining(2, 5);
  // The workspace's own spacing and the reach liquify_workspace_mesh gives it for a layer
  // no larger than the proxy.
  const double workspace = remaining(3, 3);
  std::cout << "liquify smooth remaining: coarse " << coarse << " fine " << fine_near_only << " fine+reach "
            << fine_with_reach << " workspace " << workspace << '\n';
  CHECK(std::abs(workspace - coarse) < 0.2);
  CHECK(coarse < 0.9);
  // Without a reach the fine grid's Smooth barely moves the same bump.
  CHECK(fine_near_only > coarse + 0.5 * (1.0 - coarse));
  // With it the bump goes down about as far as on the coarse grid.
  CHECK(std::abs(fine_with_reach - coarse) < 0.15);
}

// Box Blur radii above the historical 12 px range run an exact integer
// running-sum path, so a 2000 px radius costs the same per pixel as a 13 px
// one. It must equal a brute-force edge-clamped, alpha-weighted box average,
// including radii far larger than the buffer, for RGBA and RGB buffers.
// Gaussian Blur renders through Photoshop's calibrated Gaussian (the Smart
// Filter renderer), takes a decimal radius, and still accepts the integer
// radii older recipes stored.
void catalog_large_radius_blurs_match_reference_renderers() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  const auto box_reference = [](const patchy::PixelBuffer &source,
                                int radius) {
    auto expected = source;
    const auto has_alpha = source.format().channels >= 4;
    const auto taps = static_cast<double>(2 * radius + 1);
    for (int y = 0; y < source.height(); ++y) {
      for (int x = 0; x < source.width(); ++x) {
        std::array<std::int64_t, 4> sums{};
        for (int dy = -radius; dy <= radius; ++dy) {
          const auto sy = std::clamp(y + dy, 0, source.height() - 1);
          for (int dx = -radius; dx <= radius; ++dx) {
            const auto sx = std::clamp(x + dx, 0, source.width() - 1);
            const auto *px = source.pixel(sx, sy);
            const std::int64_t alpha = has_alpha ? px[3] : 255;
            for (int channel = 0; channel < 3; ++channel) {
              sums[static_cast<std::size_t>(channel)] +=
                  static_cast<std::int64_t>(px[channel]) * alpha;
            }
            sums[3] += alpha;
          }
        }
        auto *out = expected.pixel(x, y);
        for (int channel = 0; channel < 3; ++channel) {
          out[channel] = static_cast<std::uint8_t>(std::clamp(
              std::lround(sums[3] > 0
                              ? static_cast<double>(
                                    sums[static_cast<std::size_t>(channel)]) /
                                    static_cast<double>(sums[3])
                              : 0.0),
              0L, 255L));
        }
        if (has_alpha) {
          out[3] = static_cast<std::uint8_t>(std::clamp(
              std::lround(static_cast<double>(sums[3]) / (taps * taps)), 0L,
              255L));
        }
      }
    }
    return expected;
  };

  auto rgba = patchy::PixelBuffer(11, 7, patchy::PixelFormat::rgba8());
  auto rgb = patchy::PixelBuffer(6, 9, patchy::PixelFormat::rgb8());
  for (auto *buffer : {&rgba, &rgb}) {
    const auto channels = buffer->format().channels;
    for (int y = 0; y < buffer->height(); ++y) {
      for (int x = 0; x < buffer->width(); ++x) {
        auto *px = buffer->pixel(x, y);
        px[0] = static_cast<std::uint8_t>((x * 37 + y * 11) % 256);
        px[1] = static_cast<std::uint8_t>((x * 5 + y * 71) % 256);
        px[2] = static_cast<std::uint8_t>(255 - (x * 23 + y * 3) % 256);
        if (channels >= 4) {
          // Include fully transparent pixels so alpha weighting matters.
          px[3] = static_cast<std::uint8_t>((x + 2 * y) % 5 == 0
                                                ? 0
                                                : 30 + 45 * ((x + y) % 5));
        }
      }
    }
  }

  auto box = registry.default_invocation("patchy.filters.box_blur");
  for (const int radius : {13, 17, 40}) {
    for (const auto *source : {&rgba, &rgb}) {
      box.parameters["radius"] = std::int64_t{radius};
      auto actual = *source;
      registry.apply(box, actual);
      const auto expected = box_reference(*source, radius);
      CHECK(std::equal(actual.data().begin(), actual.data().end(),
                       expected.data().begin(), expected.data().end()));
    }
  }
  // The direct path at 12 px approximates the same average in doubles, so
  // the switch at 12/13 px is not a visible discontinuity.
  box.parameters["radius"] = std::int64_t{12};
  auto direct = rgba;
  registry.apply(box, direct);
  const auto direct_expected = box_reference(rgba, 12);
  for (std::size_t i = 0; i < direct.data().size(); ++i) {
    CHECK(std::abs(static_cast<int>(direct.data()[i]) -
                   static_cast<int>(direct_expected.data()[i])) <= 1);
  }
  // Above the cutoff the destructive Box Blur equals the Box Blur Smart
  // Filter's own sliding renderer on the same buffer.
  box.parameters["radius"] = std::int64_t{15};
  auto destructive_box = rgba;
  registry.apply(box, destructive_box);
  const auto smart_box = patchy::render_box_blur(
      rgba, patchy::Rect{0, 0, rgba.width(), rgba.height()}, 15.0);
  CHECK(std::equal(destructive_box.data().begin(), destructive_box.data().end(),
                   smart_box.pixels.data().begin(),
                   smart_box.pixels.data().end()));
  box.parameters["radius"] = std::int64_t{2000};
  CHECK(registry.normalize(box).has_value());
  CHECK(registry.output_margin(box, 8, 8) == 2000);

  // Gaussian: byte-identical to the Photoshop Gaussian Smart Filter renderer
  // on the same buffer, on both sides of its direct/recursive split (8 px).
  auto gaussian = registry.default_invocation("patchy.filters.gaussian_blur");
  CHECK(std::get<double>(gaussian.parameters.at("radius")) == 2.0);
  for (const double radius : {0.5, 2.5, 8.0, 40.0}) {
    gaussian.parameters["radius"] = radius;
    auto actual = rgba;
    registry.apply(gaussian, actual);
    const auto smart = patchy::render_photoshop_gaussian_blur(
        rgba, patchy::Rect{0, 0, rgba.width(), rgba.height()}, radius);
    CHECK(std::equal(actual.data().begin(), actual.data().end(),
                     smart.pixels.data().begin(), smart.pixels.data().end()));
  }
  // RGB layers stage through opaque RGBA.
  gaussian.parameters["radius"] = 3.0;
  auto gaussian_rgb = rgb;
  registry.apply(gaussian, gaussian_rgb);
  auto staged = patchy::PixelBuffer(rgb.width(), rgb.height(),
                                    patchy::PixelFormat::rgba8());
  for (int y = 0; y < rgb.height(); ++y) {
    for (int x = 0; x < rgb.width(); ++x) {
      const auto *from = rgb.pixel(x, y);
      auto *to = staged.pixel(x, y);
      to[0] = from[0];
      to[1] = from[1];
      to[2] = from[2];
      to[3] = 255;
    }
  }
  const auto staged_smart = patchy::render_photoshop_gaussian_blur(
      staged, patchy::Rect{0, 0, staged.width(), staged.height()}, 3.0);
  for (int y = 0; y < rgb.height(); ++y) {
    for (int x = 0; x < rgb.width(); ++x) {
      for (int channel = 0; channel < 3; ++channel) {
        CHECK(gaussian_rgb.pixel(x, y)[channel] ==
              staged_smart.pixels.pixel(x, y)[channel]);
      }
    }
  }
  // A legacy integer radius renders exactly like the same decimal radius.
  gaussian.parameters["radius"] = std::int64_t{3};
  auto legacy = rgb;
  registry.apply(gaussian, legacy);
  CHECK(std::equal(legacy.data().begin(), legacy.data().end(),
                   gaussian_rgb.data().begin(), gaussian_rgb.data().end()));
  // The layer grows by three radii, the Gaussian's visible tail.
  gaussian.parameters["radius"] = 2.5;
  CHECK(registry.output_margin(gaussian, 8, 8) == 8);
  gaussian.parameters["radius"] = 1000.0;
  CHECK(registry.output_margin(gaussian, 8, 8) == 3000);
}

}  // namespace

std::vector<patchy::test::TestCase> document_ops_filters_tests() {
  return {
      {"catalog_large_radius_blurs_match_reference_renderers",
       catalog_large_radius_blurs_match_reference_renderers},
      {"tool_flip_horizontal_changes_pixels_and_writes_artifact", tool_flip_horizontal_changes_pixels_and_writes_artifact},
      {"tool_flip_vertical_changes_pixels_and_writes_artifact", tool_flip_vertical_changes_pixels_and_writes_artifact},
      {"document_crop_to_selection_changes_canvas_and_writes_artifact",
       document_crop_to_selection_changes_canvas_and_writes_artifact},
      {"document_canvas_resize_expands_layers_for_editing", document_canvas_resize_expands_layers_for_editing},
      {"document_canvas_resize_to_frame_translates_by_its_origin",
       document_canvas_resize_to_frame_translates_by_its_origin},
      {"document_remove_layers_outside_canvas", document_remove_layers_outside_canvas},
      {"document_remove_layers_outside_frame_before_cropping_resize",
       document_remove_layers_outside_frame_before_cropping_resize},
      {"document_canvas_resize_keeping_pixels_releases_background",
       document_canvas_resize_keeping_pixels_releases_background},
      {"document_canvas_resize_keeps_background_when_it_fits_the_canvas",
       document_canvas_resize_keeps_background_when_it_fits_the_canvas},
      {"document_canvas_resize_honors_anchor_and_extension_color",
       document_canvas_resize_honors_anchor_and_extension_color},
      {"document_canvas_resize_preserves_offcanvas_layers_and_masks",
       document_canvas_resize_preserves_offcanvas_layers_and_masks},
      {"document_canvas_resize_explicitly_crops_layers_and_masks",
       document_canvas_resize_explicitly_crops_layers_and_masks},
      {"crop_document_expanding_rect_grows_canvas", crop_document_expanding_rect_grows_canvas},
      {"crop_document_expanding_rect_with_translucent_fill_promotes_background",
       crop_document_expanding_rect_with_translucent_fill_promotes_background},
      {"crop_document_mixed_crop_and_expand_shifts_masks_and_channels",
       crop_document_mixed_crop_and_expand_shifts_masks_and_channels},
      {"crop_document_rotated_rect_straightens_content", crop_document_rotated_rect_straightens_content},
      {"perspective_crop_document_rectifies_quad_onto_rectangle", perspective_crop_document_rectifies_quad_onto_rectangle},
      {"perspective_crop_document_fills_beyond_canvas_and_copies_rectangles",
       perspective_crop_document_fills_beyond_canvas_and_copies_rectangles},
      {"perspective_crop_document_text_rules_and_refusals", perspective_crop_document_text_rules_and_refusals},
      {"crop_document_contained_rect_matches_two_arg_overload",
       crop_document_contained_rect_matches_two_arg_overload},
      {"trim_bounds_transparent_pixels_and_side_subsets", trim_bounds_transparent_pixels_and_side_subsets},
      {"trim_bounds_corner_colors_match_exactly", trim_bounds_corner_colors_match_exactly},
      {"trim_bounds_uniform_images_leave_nothing", trim_bounds_uniform_images_leave_nothing},
      {"trim_bounds_deep_documents_compare_at_depth", trim_bounds_deep_documents_compare_at_depth},
      {"trim_bounds_tolerance_cuts_noisy_borders", trim_bounds_tolerance_cuts_noisy_borders},
      {"trim_bounds_tolerance_cuts_faint_alpha", trim_bounds_tolerance_cuts_faint_alpha},
      {"trim_bounds_tolerance_deep_documents", trim_bounds_tolerance_deep_documents},
      {"document_image_resize_scales_layers_and_writes_artifact",
       document_image_resize_scales_layers_and_writes_artifact},
      {"document_rotate_clockwise_changes_canvas_and_writes_artifact",
       document_rotate_clockwise_changes_canvas_and_writes_artifact},
      {"document_rotate_counterclockwise_changes_canvas_and_writes_artifact",
       document_rotate_counterclockwise_changes_canvas_and_writes_artifact},
      {"document_wrap_offset_rolls_content_and_inverts_exactly",
       document_wrap_offset_rolls_content_and_inverts_exactly},
      {"tool_stroke_selection_draws_border_and_writes_artifact", tool_stroke_selection_draws_border_and_writes_artifact},
      {"layer_merge_visible_creates_flattened_artifact", layer_merge_visible_creates_flattened_artifact},
      {"filters_register_and_apply", filters_register_and_apply},
      {"filters_builtin_effects_apply_and_write_artifacts", filters_builtin_effects_apply_and_write_artifacts},
      {"filter_catalog_defines_stable_named_contracts", filter_catalog_defines_stable_named_contracts},
      {"filter_auto_adjustments_keep_both_execution_paths_identical",
       filter_auto_adjustments_keep_both_execution_paths_identical},
      {"filter_invocations_normalize_scale_and_reject_bad_data",
       filter_invocations_normalize_scale_and_reject_bad_data},
      {"filter_centers_preserve_defaults_move_effects_and_survive_padding",
       filter_centers_preserve_defaults_move_effects_and_survive_padding},
      {"filter_legacy_and_named_defaults_share_kernels", filter_legacy_and_named_defaults_share_kernels},
      {"filter_named_engine_recipes_bounds_colors_and_legacy_stay_distinct",
       filter_named_engine_recipes_bounds_colors_and_legacy_stay_distinct},
      {"filter_recipe_opacity_interpolates_rgba_results",
       filter_recipe_opacity_interpolates_rgba_results},
      {"filter_recipe_native_smart_filter_mapping_is_all_or_nothing",
       filter_recipe_native_smart_filter_mapping_is_all_or_nothing},
      {"filter_recipe_scales_supports_validates_and_skips_zero_opacity",
       filter_recipe_scales_supports_validates_and_skips_zero_opacity},
      {"filter_recipe_order_and_bounds_match_explicit_execution",
       filter_recipe_order_and_bounds_match_explicit_execution},
      {"filter_recipe_render_trace_records_every_entry_input_bounds",
       filter_recipe_render_trace_records_every_entry_input_bounds},
      {"filter_recipe_expansion_keeps_fully_transparent_bounds_stable",
       filter_recipe_expansion_keeps_fully_transparent_bounds_stable},
      {"liquify_mesh_is_deterministic_and_reconstructable",
       liquify_mesh_is_deterministic_and_reconstructable},
      {"liquify_freeze_mask_protects_the_deformation_field",
       liquify_freeze_mask_protects_the_deformation_field},
      {"liquify_render_preserves_identity_and_scales_the_field",
       liquify_render_preserves_identity_and_scales_the_field},
      {"liquify_strokes_and_render_are_pinned", liquify_strokes_and_render_are_pinned},
      {"liquify_reconstruct_by_amount_respects_freeze", liquify_reconstruct_by_amount_respects_freeze},
      {"liquify_fine_grid_gives_a_small_brush_an_effect", liquify_fine_grid_gives_a_small_brush_an_effect},
      {"liquify_region_render_matches_the_full_render", liquify_region_render_matches_the_full_render},
      {"liquify_patches_undo_and_redo_only_the_touched_tiles", liquify_patches_undo_and_redo_only_the_touched_tiles},
      {"liquify_freeze_mask_region_matches_freeze_strength", liquify_freeze_mask_region_matches_freeze_strength},
      {"liquify_smooth_reach_keeps_the_brush_strength_on_a_fine_grid",
       liquify_smooth_reach_keeps_the_brush_strength_on_a_fine_grid},
      {"document_rotate_arbitrary_quarter_turn_matches_rotate_right",
       document_rotate_arbitrary_quarter_turn_matches_rotate_right},
      {"document_rotate_arbitrary_expands_canvas_to_fit", document_rotate_arbitrary_expands_canvas_to_fit},
      {"folder_masks_follow_whole_image_changes", folder_masks_follow_whole_image_changes},
      {"folder_vector_masks_follow_whole_image_changes", folder_vector_masks_follow_whole_image_changes},
      {"folder_masks_turn_with_the_rendered_picture", folder_masks_turn_with_the_rendered_picture},
  };
}
