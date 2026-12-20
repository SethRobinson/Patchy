#include <QImage>
#include <atomic>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
// Part 2 of the brush-engine stroke UI test group (see
// brush_engine_stroke_tests.cpp): Spot Healing, Remove Object, the Patch tool,
// and the retouch Sample choice. The heal commits are pinned
// byte-exact on synthetic documents whose uniform surroundings make the
// frequency-separation math collapse to known values.
#include "core/adjustment_layer.hpp"
#include "core/blend_math.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/layer_tree.hpp"
#include "core/pixel_depth.hpp"
#include "core/red_eye.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/qt_paths.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/modifier_names.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tool_palette_layout.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "remove_object_fixture.hpp"
#include "local_psd_fixtures.hpp"
#include <QApplication>
#include <functional>
#include <memory>
#include <QTimer>
#include <QSpinBox>
#include <QMenu>
#include <QSlider>
#include <QTest>
#include <QToolBar>
#include <QToolButton>
#include <QLabel>
#include <QListWidget>
#include <QAction>
#include <QPainter>
#include <QStatusBar>
#include <QDialog>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QPoint>
#include <QPushButton>
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

void ui_retouch_sample_all_layers_switches_clone_and_healing_source() {
  patchy::Document document(48, 16, patchy::PixelFormat::rgba8());
  auto base_pixels = solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(200, 50, 25, 255));
  auto* base_detail = base_pixels.pixel(4, 8);
  base_detail[0] = 240;
  base_detail[1] = 90;
  base_detail[2] = 60;
  document.add_pixel_layer("Base", std::move(base_pixels));
  auto edit_pixels = solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(10, 20, 30, 255));
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < 24; ++x) {
      edit_pixels.pixel(x, y)[3] = 0;
    }
  }
  auto& edit_layer = document.add_pixel_layer("Edit", std::move(edit_pixels));
  document.set_active_layer(edit_layer.id());

  patchy::ui::CanvasWidget canvas;
  canvas.resize(192, 64);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Clone);
  canvas.set_brush_size(1);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.set_healing_diffusion(5);
  // Unaligned keeps every stroke reading from the Alt-clicked source point.
  canvas.set_clone_aligned(false);
  canvas.show();
  QApplication::processEvents();
  // The default preserves the historical always-merged sampling.
  CHECK(canvas.retouch_sample_layers() == patchy::SampleLayers::AllLayers);

  const auto stroke_at = [&canvas](QPoint point) {
    const auto widget_point = canvas.widget_position_for_document_point(point);
    send_mouse(canvas, QEvent::MouseButtonPress, widget_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseButtonRelease, widget_point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto source = canvas.widget_position_for_document_point(QPoint(4, 8));
  send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);

  // Checked: the clone source reads the merged composite (the Base layer shows
  // through the transparent half of Edit).
  stroke_at(QPoint(36, 8));
  const auto* cloned = edit_layer.pixels().pixel(36, 8);
  CHECK(cloned[0] == 240 && cloned[1] == 90 && cloned[2] == 60 && cloned[3] == 255);

  // Checked healing: detail from the composite source carried into the Edit
  // layer's local tone: (10,20,30) + (240,90,60) - (200,50,25). At x = 30 the rim the
  // heal averages (Diffusion 5: 4 px around the footprint) stays clear of the clone at 36.
  canvas.set_tool(patchy::ui::CanvasTool::Healing);
  stroke_at(QPoint(30, 8));
  const auto* healed = edit_layer.pixels().pixel(30, 8);
  CHECK(healed[0] == 50 && healed[1] == 60 && healed[2] == 65 && healed[3] == 255);

  // Current Layer: the same source point sampled from the active layer alone is
  // fully transparent, so the clone writes transparency.
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentLayer);
  canvas.set_tool(patchy::ui::CanvasTool::Clone);
  stroke_at(QPoint(40, 8));
  CHECK(edit_layer.pixels().pixel(40, 8)[3] == 0);
}

// Current & Below (GitHub issue 382): the snapshot is the active layer and everything
// under it, so a clone or heal on an empty layer above the photo reads the photo while a
// layer above (here at the root, over the group holding the target) stays out of it.
void ui_retouch_sample_current_and_below_heals_empty_layer_above_photo() {
  patchy::Document document(48, 16, patchy::PixelFormat::rgba8());
  auto photo = solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(200, 50, 25, 255));
  auto* detail = photo.pixel(4, 8);
  detail[0] = 240;
  detail[1] = 90;
  detail[2] = 60;
  document.add_pixel_layer("Photo", std::move(photo));
  patchy::Layer group(document.allocate_layer_id(), "Retouch", patchy::LayerKind::Group);
  patchy::Layer heal(document.allocate_layer_id(), "Heal",
                     solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto heal_id = heal.id();
  group.children().push_back(std::move(heal));
  document.add_layer(std::move(group));
  auto cover = solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(cover, QRect(0, 0, 12, 16), QColor(0, 0, 255));
  document.add_pixel_layer("Cover", std::move(cover));
  document.set_active_layer(heal_id);
  const auto heal_pixel = [&document, heal_id](QPoint point) {
    const auto* layer = std::as_const(document).find_layer(heal_id);
    const auto bounds = layer->bounds();
    const auto* px = layer->pixels().pixel(point.x() - bounds.x, point.y() - bounds.y);
    return QColor(px[0], px[1], px[2], px[3]);
  };

  patchy::ui::CanvasWidget canvas;
  canvas.resize(192, 64);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Clone);
  canvas.set_brush_size(1);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.set_healing_diffusion(5);
  canvas.set_clone_aligned(false);
  canvas.show();
  QApplication::processEvents();
  const auto stroke_at = [&canvas](QPoint point) {
    const auto widget_point = canvas.widget_position_for_document_point(point);
    send_mouse(canvas, QEvent::MouseButtonPress, widget_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseButtonRelease, widget_point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto source = canvas.widget_position_for_document_point(QPoint(4, 8));
  send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);

  // All Layers reads the blue Cover over the source point.
  canvas.set_retouch_sample_layers(patchy::SampleLayers::AllLayers);
  stroke_at(QPoint(40, 8));
  CHECK(heal_pixel(QPoint(40, 8)) == QColor(0, 0, 255, 255));
  // Current Layer reads the empty Heal layer: nothing to copy.
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentLayer);
  stroke_at(QPoint(38, 8));
  CHECK(heal_pixel(QPoint(38, 8)).alpha() == 0);
  // Current & Below leaves the Cover out and copies the photo's detail.
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentAndBelow);
  CHECK(canvas.retouch_sample_layers() == patchy::SampleLayers::CurrentAndBelow);
  stroke_at(QPoint(36, 8));
  CHECK(heal_pixel(QPoint(36, 8)) == QColor(240, 90, 60, 255));
  // Healing onto the empty layer: the photo's detail over the photo's own tone,
  // (200,50,25) + (240,90,60) - (200,50,25), written opaque into the empty layer.
  canvas.set_tool(patchy::ui::CanvasTool::Healing);
  stroke_at(QPoint(30, 8));
  CHECK(heal_pixel(QPoint(30, 8)) == QColor(240, 90, 60, 255));
  // A No Adjustments value is not a retouch choice; it reads as its base.
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentAndBelowNoAdjustments);
  CHECK(canvas.retouch_sample_layers() == patchy::SampleLayers::CurrentAndBelow);
}

// The layered test file for the Healing Brush group (GitHub issues 380 to 383), as the
// artifact test-artifacts/issue-382-healing-layers.psd: a grainy synthetic "photo" with
// dark spots and a scratch to heal, an empty "Heal here" layer above it (active), and a
// Curves layer over both. It must read back with its three layers and the same composite.
// The healing test document: a grainy synthetic "photo" with dark spots and a scratch,
// an empty "Heal here" layer above it (active), and a Curves layer over both.
patchy::Document healing_test_document() {
  constexpr int kWidth = 480;
  constexpr int kHeight = 320;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  auto photo = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
  const auto grain = [](int x, int y) {
    auto value = static_cast<std::uint64_t>(y) * 7919U + static_cast<std::uint64_t>(x) * 104729U + 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    value ^= value >> 31U;
    return static_cast<int>(value % 25U) - 12;
  };
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      int r = 0;
      int g = 0;
      int b = 0;
      if (y < 150) {
        r = 110 + y / 3;
        g = 150 + y / 4;
        b = 215 - y / 10;
      } else {
        r = 120 - (y - 150) / 6 + (x % 40) / 8;
        g = 140 - (y - 150) / 5;
        b = 70 - (y - 150) / 10;
      }
      const auto noise = grain(x, y);
      auto* px = photo.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(std::clamp(r + noise, 0, 255));
      px[1] = static_cast<std::uint8_t>(std::clamp(g + noise, 0, 255));
      px[2] = static_cast<std::uint8_t>(std::clamp(b + noise, 0, 255));
    }
  }
  // Dark spots and one scratch: the blemishes to heal.
  for (const auto& [cx, cy, radius] : std::array<std::array<int, 3>, 6>{
           {{90, 60, 6}, {300, 90, 5}, {380, 40, 4}, {140, 230, 7}, {260, 260, 5}, {410, 210, 6}}}) {
    for (int y = cy - radius; y <= cy + radius; ++y) {
      for (int x = cx - radius; x <= cx + radius; ++x) {
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= radius * radius) {
          auto* px = photo.pixel(x, y);
          px[0] = static_cast<std::uint8_t>(px[0] / 4);
          px[1] = static_cast<std::uint8_t>(px[1] / 4);
          px[2] = static_cast<std::uint8_t>(px[2] / 4);
        }
      }
    }
  }
  for (int x = 180; x < 330; ++x) {
    const auto y = 190 + (x - 180) / 6;
    auto* px = photo.pixel(x, y);
    px[0] = 235;
    px[1] = 235;
    px[2] = 230;
  }
  document.add_pixel_layer("Photo", std::move(photo));
  auto& heal = document.add_pixel_layer(
      "Heal here", solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto heal_id = heal.id();
  patchy::AdjustmentSettings curves;
  curves.kind = patchy::AdjustmentKind::Curves;
  curves.curves.rgb = {{0, 0}, {64, 40}, {192, 215}, {255, 255}};
  patchy::Layer curves_layer(document.allocate_layer_id(), "Curves", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(curves_layer, curves);
  document.add_layer(std::move(curves_layer));
  document.set_active_layer(heal_id);
  return document;
}

void ui_retouch_healing_test_psd_round_trips() {
  auto document = healing_test_document();
  const auto heal_id = *document.active_layer_id();

  ensure_artifact_dir();
  const auto path = QStringLiteral("test-artifacts/issue-382-healing-layers.psd");
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(path));
  const auto reread = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(path));
  CHECK(reread.layers().size() == 3);
  CHECK(reread.layers().size() == 3 && reread.layers()[2].kind() == patchy::LayerKind::Adjustment);
  const auto composite = patchy::ui::qimage_from_document(document, true);
  const auto reread_composite = patchy::ui::qimage_from_document(reread, true);
  for (const auto& point : {QPoint(90, 60), QPoint(200, 100), QPoint(250, 200), QPoint(470, 310)}) {
    CHECK(color_close(reread_composite.pixelColor(point), composite.pixelColor(point), 1));
  }

  // The issue shot for the source crosshair (GitHub issue 380): healing the spot at
  // (300, 90) onto the empty layer with Current & Below, mid-stroke, the crosshair 34 px
  // to the right where the stroke samples.
  patchy::ui::CanvasWidget canvas;
  canvas.resize(760, 520);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Healing);
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentAndBelow);
  canvas.set_retouch_ignore_adjustments(true);
  canvas.set_brush_size(16);
  canvas.set_brush_softness(30);
  canvas.set_clone_aligned(false);
  canvas.show();
  QApplication::processEvents();
  canvas.set_view_zoom(1.5);
  QApplication::processEvents();
  const auto at = [&canvas](QPoint point) { return canvas.widget_position_for_document_point(point); };
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(330, 92)), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(330, 92)), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(296, 88)), Qt::LeftButton, Qt::LeftButton);
  for (const auto& point : {QPoint(298, 89), QPoint(300, 90), QPoint(302, 91)}) {
    send_mouse(canvas, QEvent::MouseMove, at(point), Qt::LeftButton, Qt::LeftButton);
  }
  QApplication::processEvents();
  CHECK(canvas.retouch_source_indicator() == QPoint(336, 95));
  save_widget_artifact("issue_380_healing_source_indicator", canvas);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(302, 91)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  // The heal landed on the empty layer, over the dark spot, and nothing else changed.
  const auto* heal_layer = std::as_const(document).find_layer(heal_id);
  const auto heal_bounds = heal_layer->bounds();
  CHECK(heal_layer->pixels().pixel(300 - heal_bounds.x, 90 - heal_bounds.y)[3] == 255);
  CHECK(std::as_const(document).layers()[0].pixels().pixel(300, 90)[0] < 60);
}

// The Healing Brush heals a blemish wider than its Diffusion ring (the follow-up to GitHub
// issue 382): the whole footprint takes the tone around the stroke, so a dark spot blends
// into the sky instead of staying a dark blotch. Seth's settings: All Layers with Ignore
// Adjustment Layers, size 31, Diffusion 6, healing onto the empty layer under the Curves.
void ui_healing_brush_heals_a_spot_wider_than_the_ring() {
  auto document = healing_test_document();
  patchy::ui::CanvasWidget canvas;
  canvas.resize(760, 520);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Healing);
  canvas.set_retouch_sample_layers(patchy::SampleLayers::AllLayers);
  canvas.set_retouch_ignore_adjustments(true);
  canvas.set_brush_size(31);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.set_healing_diffusion(6);
  canvas.set_clone_aligned(false);
  canvas.show();
  QApplication::processEvents();
  const auto at = [&canvas](QPoint point) { return canvas.widget_position_for_document_point(point); };
  // The spot at (90, 60), radius 6, in the sky; the source is clean sky on the same row.
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(140, 60)), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(140, 60)), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(88, 60)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(90, 60)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(92, 60)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(92, 60)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  const auto composite = patchy::ui::qimage_from_document(document, true);
  // Mean color over the spot (radius 6) and over a ring around the stroke (22..28 px).
  const auto mean = [&composite](int inner, int outer) {
    std::array<double, 3> sum{};
    int count = 0;
    for (int y = 60 - outer; y <= 60 + outer; ++y) {
      for (int x = 90 - outer; x <= 90 + outer; ++x) {
        const auto d2 = (x - 90) * (x - 90) + (y - 60) * (y - 60);
        if (d2 < inner * inner || d2 > outer * outer) {
          continue;
        }
        const auto color = composite.pixelColor(x, y);
        sum[0] += color.red();
        sum[1] += color.green();
        sum[2] += color.blue();
        ++count;
      }
    }
    return std::array<double, 3>{sum[0] / count, sum[1] / count, sum[2] / count};
  };
  // The issue shot first: a failed check ends the test.
  save_image_artifact("issue_382_healed_spot",
                      composite.copy(QRect(50, 30, 80, 60)).scaled(320, 240, Qt::IgnoreAspectRatio, Qt::FastTransformation));
  const auto spot = mean(0, 6);
  const auto around = mean(22, 28);
  std::fprintf(stderr, "  spot %.1f %.1f %.1f, around %.1f %.1f %.1f\n", spot[0], spot[1], spot[2], around[0],
               around[1], around[2]);
  for (std::size_t channel = 0; channel < 3U; ++channel) {
    CHECK(std::abs(spot[channel] - around[channel]) < 8.0);
  }
}

// Ignore Adjustment Layers (GitHub issue 383): with it on, the composite samples leave
// every adjustment layer out, so an Invert above the target (All Layers) or between the
// photo and the target (Current & Below) is not sampled into the clone; off, it is.
void ui_retouch_ignore_adjustment_layers_leaves_adjustments_out_of_sample() {
  patchy::Document document(48, 16, patchy::PixelFormat::rgba8());
  auto photo = solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(200, 50, 25, 255));
  auto* detail = photo.pixel(4, 8);
  detail[0] = 240;
  detail[1] = 90;
  detail[2] = 60;
  document.add_pixel_layer("Photo", std::move(photo));
  patchy::AdjustmentSettings invert;
  invert.kind = patchy::AdjustmentKind::Invert;
  patchy::Layer invert_below(document.allocate_layer_id(), "Invert below", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(invert_below, invert);
  invert_below.set_visible(false);
  const auto invert_below_id = invert_below.id();
  document.add_layer(std::move(invert_below));
  auto& heal = document.add_pixel_layer("Heal", solid_pixels(48, 16, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto heal_id = heal.id();
  patchy::Layer invert_above(document.allocate_layer_id(), "Invert above", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(invert_above, invert);
  const auto invert_above_id = invert_above.id();
  document.add_layer(std::move(invert_above));
  document.set_active_layer(heal_id);
  const auto heal_pixel = [&document, heal_id](QPoint point) {
    const auto* layer = std::as_const(document).find_layer(heal_id);
    const auto bounds = layer->bounds();
    const auto* px = layer->pixels().pixel(point.x() - bounds.x, point.y() - bounds.y);
    return QColor(px[0], px[1], px[2], px[3]);
  };

  patchy::ui::CanvasWidget canvas;
  canvas.resize(192, 64);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Clone);
  canvas.set_brush_size(1);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.set_clone_aligned(false);
  canvas.show();
  QApplication::processEvents();
  const auto stroke_at = [&canvas](QPoint point) {
    const auto widget_point = canvas.widget_position_for_document_point(point);
    send_mouse(canvas, QEvent::MouseButtonPress, widget_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseButtonRelease, widget_point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto source = canvas.widget_position_for_document_point(QPoint(4, 8));
  send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  const QColor original(240, 90, 60, 255);
  const QColor inverted(15, 165, 195, 255);
  CHECK(!canvas.retouch_ignore_adjustments());

  // All Layers with the Invert above the target.
  canvas.set_retouch_sample_layers(patchy::SampleLayers::AllLayers);
  stroke_at(QPoint(40, 8));
  CHECK(color_close(heal_pixel(QPoint(40, 8)), inverted, 1));
  canvas.set_retouch_ignore_adjustments(true);
  CHECK(canvas.retouch_effective_sample_layers() == patchy::SampleLayers::AllLayersNoAdjustments);
  stroke_at(QPoint(38, 8));
  CHECK(color_close(heal_pixel(QPoint(38, 8)), original, 1));

  // Current & Below with the Invert between the photo and the target.
  document.find_layer(invert_above_id)->set_visible(false);
  document.find_layer(invert_below_id)->set_visible(true);
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentAndBelow);
  CHECK(canvas.retouch_effective_sample_layers() == patchy::SampleLayers::CurrentAndBelowNoAdjustments);
  stroke_at(QPoint(36, 8));
  CHECK(color_close(heal_pixel(QPoint(36, 8)), original, 1));
  canvas.set_retouch_ignore_adjustments(false);
  stroke_at(QPoint(34, 8));
  CHECK(color_close(heal_pixel(QPoint(34, 8)), inverted, 1));

  // Current Layer reads no composite, so the toggle changes nothing there.
  canvas.set_retouch_ignore_adjustments(true);
  canvas.set_retouch_sample_layers(patchy::SampleLayers::CurrentLayer);
  CHECK(canvas.retouch_effective_sample_layers() == patchy::SampleLayers::CurrentLayer);
}

// The Healing Brush's Mode (GitHub issue 381) on a two-tone fixture: the source detail
// (230,100,90) sits on (200,60,40) and the strokes land on (80,120,160), so the classic
// heal is D + detail - A = (110,160,210). Replace writes the source as sampled; each
// blend mode writes that healed color blended over the destination with the layer mode.
void ui_healing_brush_modes_blend_the_healed_color() {
  using patchy::ui::HealingMode;
  const auto make_document = [] {
    patchy::Document document(160, 16, patchy::PixelFormat::rgba8());
    auto pixels = solid_pixels(160, 16, patchy::PixelFormat::rgba8(), QColor(80, 120, 160, 255));
    fill_pixel_rect(pixels, QRect(0, 0, 24, 16), QColor(200, 60, 40));
    auto* detail = pixels.pixel(4, 8);
    detail[0] = 230;
    detail[1] = 100;
    detail[2] = 90;
    document.add_pixel_layer("Photo", std::move(pixels));
    return document;
  };
  const std::array<std::uint8_t, 3> destination{80, 120, 160};
  const std::array<std::uint8_t, 3> healed{110, 160, 210};
  struct Case {
    HealingMode mode;
    std::array<std::uint8_t, 3> expected;
  };
  const std::array<Case, 8> cases{{
      {HealingMode::Normal, healed},
      {HealingMode::Replace, {230, 100, 90}},
      {HealingMode::Multiply, patchy::blend_rgb(healed, destination, patchy::BlendMode::Multiply)},
      {HealingMode::Screen, patchy::blend_rgb(healed, destination, patchy::BlendMode::Screen)},
      {HealingMode::Darken, {80, 120, 160}},
      {HealingMode::Lighten, healed},
      {HealingMode::Color, patchy::blend_rgb(healed, destination, patchy::BlendMode::Color)},
      {HealingMode::Luminosity, patchy::blend_rgb(healed, destination, patchy::BlendMode::Luminosity)},
  }};
  CHECK(patchy::ui::healing_mode_from_token("luminosity") == HealingMode::Luminosity);
  CHECK(patchy::ui::healing_mode_token(HealingMode::Replace) == "replace");
  CHECK(!patchy::ui::healing_mode_from_token("overlay").has_value());
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16}) {
    patchy::set_deep_editing_override(true);
    auto document = make_document();
    if (depth != patchy::BitDepth::UInt8) {
      patchy::convert_document_depth(document, depth);
    }
    patchy::ui::CanvasWidget canvas;
    canvas.resize(640, 64);
    canvas.set_document(&document);
    canvas.set_tool(patchy::ui::CanvasTool::Healing);
    canvas.set_brush_size(1);
    canvas.set_brush_opacity(100);
    canvas.set_brush_softness(0);
    canvas.set_healing_diffusion(5);
    canvas.set_clone_aligned(false);
    canvas.show();
    QApplication::processEvents();
    const auto source = canvas.widget_position_for_document_point(QPoint(4, 8));
    send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
    send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
    // 14 px apart: each heal averages the rim 4 px around its footprint (Diffusion 5),
    // which must not reach an earlier stroke's result.
    int x = 40;
    for (const auto& [mode, expected] : cases) {
      canvas.set_healing_mode(mode);
      CHECK(canvas.healing_mode() == mode);
      const auto point = canvas.widget_position_for_document_point(QPoint(x, 8));
      send_mouse(canvas, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
      send_mouse(canvas, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      const auto actual = patchy::ui::qimage_from_document(document, true).pixelColor(x, 8);
      const QColor wanted(expected[0], expected[1], expected[2]);
      if (!color_close(actual, wanted, depth == patchy::BitDepth::UInt8 ? 1 : 2)) {
        std::fprintf(stderr, "  depth %d mode %d: %s, expected %s\n", static_cast<int>(depth), static_cast<int>(mode),
                     qPrintable(actual.name()), qPrintable(wanted.name()));
      }
      CHECK(color_close(actual, wanted, depth == patchy::BitDepth::UInt8 ? 1 : 2));
      x += 14;
    }
    patchy::set_deep_editing_override(std::nullopt);
  }
}

// The Healing Brush's Mode combo (GitHub issue 381): shown for the Healing Brush only,
// eight entries, reaching the canvas, the saved settings and every new document.
void ui_healing_mode_option_persists_and_reaches_new_documents() {
  SettingsValueRestorer mode_restorer(QStringLiteral("tools/healingMode"));
  patchy::ui::app_settings().remove(QStringLiteral("tools/healingMode"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("healingModeCombo"));
  CHECK(combo != nullptr);
  if (combo == nullptr) {
    return;
  }
  require_action_by_text(window, QStringLiteral("Clone"))->trigger();
  QApplication::processEvents();
  CHECK(!combo->isVisible());
  require_action_by_text(window, QStringLiteral("Healing Brush"))->trigger();
  QApplication::processEvents();
  CHECK(combo->isVisible());
  CHECK(combo->count() == 8);
  CHECK(combo->itemText(0) == QStringLiteral("Normal"));
  CHECK(combo->itemText(1) == QStringLiteral("Replace"));
  CHECK(combo->itemText(7) == QStringLiteral("Luminosity"));
  auto* canvas = require_canvas(window);
  CHECK(canvas->healing_mode() == patchy::ui::HealingMode::Normal);
  combo->setCurrentIndex(combo->findData(static_cast<int>(patchy::ui::HealingMode::Luminosity)));
  QApplication::processEvents();
  CHECK(canvas->healing_mode() == patchy::ui::HealingMode::Luminosity);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("tools/healingMode")).toString() ==
        QStringLiteral("luminosity"));
  patchy::ui::MainWindowTestAccess::create_default_document(window);
  QApplication::processEvents();
  CHECK(require_canvas(window)->healing_mode() == patchy::ui::HealingMode::Luminosity);
  combo->setCurrentIndex(0);
  QApplication::processEvents();
}

// Healing Brush cursor feedback (GitHub issue 380): not-allowed with no source and with
// no pixel layer, the source cursor while Alt is held, the four-way arrow while Ctrl is
// held and a Ctrl drag moves the layer, and while painting a crosshair follows the point
// the stroke samples.
void ui_healing_brush_cursor_feedback_and_ctrl_move() {
  patchy::Document document(64, 32, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 32, patchy::PixelFormat::rgba8(), QColor(180, 140, 100, 255));
  fill_pixel_rect(pixels, QRect(4, 4, 8, 8), QColor(60, 90, 160));
  auto& layer = document.add_pixel_layer("Photo", std::move(pixels));
  const auto layer_id = layer.id();
  patchy::ui::CanvasWidget canvas;
  canvas.resize(512, 256);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Healing);
  canvas.set_brush_size(1);
  canvas.set_brush_opacity(100);
  canvas.set_clone_aligned(false);
  canvas.show();
  QApplication::processEvents();
  const auto at = [&canvas](QPoint document_point) { return canvas.widget_position_for_document_point(document_point); };
  const auto hover = [&](QPoint document_point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(canvas, QEvent::MouseMove, at(document_point), Qt::NoButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
  };
  const QPoint source_hotspot(12, 12);

  // No source yet: not allowed; Alt shows the source cursor and lets go of it.
  hover(QPoint(40, 16));
  CHECK(canvas.cursor().shape() == Qt::ForbiddenCursor);
  send_key_press(canvas, Qt::Key_Alt);
  CHECK(canvas.cursor().shape() == Qt::BitmapCursor);
  CHECK(canvas.cursor().hotSpot() == source_hotspot);
  send_key_release(canvas, Qt::Key_Alt, Qt::AltModifier);
  CHECK(canvas.cursor().shape() == Qt::ForbiddenCursor);
  hover(QPoint(40, 16), Qt::AltModifier);
  CHECK(canvas.cursor().hotSpot() == source_hotspot);

  // With a source the brush cursor returns; Ctrl shows the temporary Move.
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(8, 8)), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(8, 8)), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  hover(QPoint(40, 16));
  CHECK(canvas.cursor().shape() == Qt::BitmapCursor);
  CHECK(canvas.cursor().hotSpot() != source_hotspot);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(canvas.cursor().shape() == Qt::SizeAllCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  CHECK(canvas.cursor().shape() == Qt::BitmapCursor);

  // While painting, the indicator sits at the brush point plus the source offset.
  CHECK(!canvas.retouch_source_indicator().has_value());
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(40, 16)), Qt::LeftButton, Qt::LeftButton);
  CHECK(canvas.retouch_source_indicator() == QPoint(8, 8));
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(44, 18)), Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.retouch_source_indicator() == QPoint(12, 10));
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(44, 18)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!canvas.retouch_source_indicator().has_value());

  // A Ctrl drag moves the layer instead of healing.
  const auto bounds_before = std::as_const(document).find_layer(layer_id)->bounds();
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(30, 16)), Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  CHECK(canvas.cursor().shape() == Qt::SizeAllCursor);
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(36, 16)), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(40, 16)), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(40, 16)), Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  QApplication::processEvents();
  const auto bounds_after = std::as_const(document).find_layer(layer_id)->bounds();
  CHECK(bounds_after.x == bounds_before.x + 10);
  CHECK(bounds_after.y == bounds_before.y);
  CHECK(canvas.cursor().shape() == Qt::SizeAllCursor);

  // No pixel layer selected: not allowed again.
  document.clear_active_layer();
  hover(QPoint(20, 16));
  CHECK(canvas.cursor().shape() == Qt::ForbiddenCursor);
}

// Picking a painting tool puts its gestures in the status bar (GitHub issues 421, 423), kept
// short (the reporter's follow-up on 421): only the ones painting does not reveal, the tool's
// own Alt click (or Alt drag: Dodge, Burn, Blur and Sharpen name the opposite tool it paints
// with, GitHub issue 662), Shift+click and Alt+right-drag, with the platform's modifier names.
// The Ctrl move and "drag to paint" are left out.
void ui_paint_tool_hints_name_shared_gestures() {
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1500, 780);
  QApplication::processEvents();
  struct ToolHint {
    const char* action;
    const char* prefix;
  };
  const std::array<ToolHint, 13> tools{{
      {"toolBrushAction", "Brush: Shift+click draws a line, %1+click picks a color, "},
      {"toolCloneAction", "Clone: %1+click sets the source, Shift+click draws a line, "},
      {"toolMixerBrushAction", "Mixer Brush: Shift+click draws a line, %1+click picks a color, "},
      {"toolPatternStampAction", "Pattern Stamp: Shift+click draws a line, "},
      {"toolEraserAction", "Eraser: Shift+click draws a line, "},
      {"toolHealingBrushAction", "Healing Brush: %1+click sets the source, Shift+click draws a line, "},
      {"toolSpotHealingAction", "Spot Healing: Shift+click draws a line, "},
      {"toolSmudgeAction", "Smudge: Shift+click draws a line, "},
      {"toolDodgeAction", "Dodge: %1+drag paints with Burn, Shift+click draws a line, "},
      {"toolBurnAction", "Burn: %1+drag paints with Dodge, Shift+click draws a line, "},
      {"toolSpongeAction", "Sponge: Shift+click draws a line, "},
      {"toolBlurAction", "Blur: %1+drag paints with Sharpen, Shift+click draws a line, "},
      {"toolSharpenAction", "Sharpen: %1+drag paints with Blur, Shift+click draws a line, "},
  }};
  const auto alt = patchy::ui::alt_key_name();
  const auto ctrl = patchy::ui::ctrl_key_name();
  QList<QImage> strips;
  std::vector<QString> messages;
  for (const auto& tool : tools) {
    auto* action = window.findChild<QAction*>(QString::fromLatin1(tool.action));
    messages.push_back(action == nullptr ? QString() : (action->trigger(), window.statusBar()->currentMessage()));
    std::cout << tool.action << ": " << messages.back().toStdString() << std::endl;
    if (strips.size() < 2) {
      strips << window.statusBar()->grab().toImage();
    }
  }
  require_action(window, "toolMoveAction")->trigger();
  QApplication::processEvents();
  save_stacked_artifact("issue421_paint_tool_status_hints", strips);
  for (std::size_t index = 0; index < tools.size(); ++index) {
    const auto& tool = tools[index];
    const auto& message = messages[index];
    // replace(), not arg(): most prefixes name no modifier, and arg() warns on those.
    CHECK(message.startsWith(QString::fromLatin1(tool.prefix).replace(QStringLiteral("%1"), alt)));
    CHECK(message.endsWith(alt + QStringLiteral("+right-drag changes size and softness.")));
    CHECK(!message.contains(ctrl + QLatin1Char('+')));
    CHECK(!message.contains(QStringLiteral("drag to paint")));
    CHECK(!message.contains(QLatin1Char('%')));
    CHECK(message.size() <= 120);
  }
}

// Every painting tool's Ctrl (GitHub issues 380, 421, 423): a Ctrl+click that never drags
// selects the topmost layer with a visible pixel under the pointer and paints nothing, a
// Ctrl+click on empty space keeps the selection, and a Ctrl+drag still moves the selected layer.
void ui_paint_tools_ctrl_click_selects_layer_ctrl_drag_moves() {
  patchy::Document document(64, 32, patchy::PixelFormat::rgba8());
  auto back = solid_pixels(64, 32, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(back, QRect(0, 0, 32, 32), QColor(200, 200, 200));
  const auto back_id = document.add_pixel_layer("Back", std::move(back)).id();
  auto dot = solid_pixels(64, 32, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(dot, QRect(8, 8, 8, 8), QColor(40, 80, 160));
  const auto dot_id = document.add_pixel_layer("Dot", std::move(dot)).id();
  patchy::ui::CanvasWidget canvas;
  canvas.resize(512, 256);
  canvas.set_document(&document);
  canvas.set_brush_size(4);
  canvas.set_brush_opacity(100);
  canvas.set_primary_color(QColor(255, 0, 0));
  canvas.set_snap_enabled(false);
  canvas.show();
  QApplication::processEvents();
  const auto at = [&canvas](QPoint document_point) { return canvas.widget_position_for_document_point(document_point); };
  const auto ctrl_click = [&](QPoint document_point) {
    send_mouse(canvas, QEvent::MouseButtonPress, at(document_point), Qt::LeftButton, Qt::LeftButton,
               Qt::ControlModifier);
    send_mouse(canvas, QEvent::MouseButtonRelease, at(document_point), Qt::LeftButton, Qt::NoButton,
               Qt::ControlModifier);
    QApplication::processEvents();
  };
  const auto active = [&document] { return std::as_const(document).active_layer_id(); };
  const auto pixel_red = [&document](patchy::LayerId id, int x, int y) {
    return std::as_const(document).find_layer(id)->pixels().pixel(x, y)[0];
  };
  for (const auto tool : {patchy::ui::CanvasTool::Brush, patchy::ui::CanvasTool::Clone,
                          patchy::ui::CanvasTool::PatternStamp, patchy::ui::CanvasTool::Eraser,
                          patchy::ui::CanvasTool::Dodge}) {
    canvas.set_tool(tool);
    document.set_active_layer(back_id);
    canvas.set_selected_layer_ids({back_id});
    QApplication::processEvents();
    ctrl_click(QPoint(12, 12));
    CHECK(active() == dot_id);
    CHECK(pixel_red(dot_id, 12, 12) == 40U);
    CHECK(pixel_red(back_id, 12, 12) == 200U);
    ctrl_click(QPoint(48, 16));  // nothing visible there: the selection stays
    CHECK(active() == dot_id);
    ctrl_click(QPoint(24, 20));
    CHECK(active() == back_id);
    CHECK(pixel_red(back_id, 24, 20) == 200U);
  }

  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(canvas.cursor().shape() == Qt::SizeAllCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  CHECK(canvas.cursor().shape() != Qt::SizeAllCursor);
  const auto bounds_before = std::as_const(document).find_layer(back_id)->bounds();
  send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(20, 16)), Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(26, 16)), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(canvas, QEvent::MouseMove, at(QPoint(30, 16)), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(30, 16)), Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  QApplication::processEvents();
  const auto bounds_after = std::as_const(document).find_layer(back_id)->bounds();
  CHECK(bounds_after.x == bounds_before.x + 10);
  CHECK(bounds_after.y == bounds_before.y);
  CHECK(active() == back_id);
}

// Ctrl+Alt (Cmd+Option) with a painting tool (GitHub issue 865 follow-up): a drag moves a copy
// of the selected layer, the Move tool's Alt-drag, and leaves the original where it was; a
// Ctrl+Alt click copies nothing, paints nothing and picks no color; Alt pressed after a Ctrl
// press keeps the plain move, as the Move tool reads Alt at the press.
void ui_paint_tools_ctrl_alt_drag_moves_a_copy() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(140, 100, patchy::PixelFormat::rgba8(), QColor(245, 245, 245, 255)));
  patchy::Layer red(document.allocate_layer_id(), "Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  const auto red_id = red.id();
  document.add_layer(std::move(red));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Alt Copy"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  canvas->set_snap_enabled(false);
  auto& live = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_count = [&] { return patchy::layer_tree_count(std::as_const(live).layers()); };
  const auto ctrl_alt = Qt::KeyboardModifiers(Qt::ControlModifier | Qt::AltModifier);
  const auto start = canvas->widget_position_for_document_point(QPoint(24, 24));
  auto* undo_action = require_action_by_text(window, QStringLiteral("Undo"));
  auto* redo_action = require_action_by_text(window, QStringLiteral("Redo"));
  auto* history_list = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(undo_action != nullptr && redo_action != nullptr && history_list != nullptr);
  if (undo_action == nullptr || redo_action == nullptr || history_list == nullptr) {
    return;
  }
  const auto undo_depth = [&window] { return patchy::ui::MainWindowTestAccess::active_session_undo_depth(window); };
  const auto history_rows = [history_list] {
    QApplication::processEvents();
    return history_list->count();
  };

  bool first_tool = true;
  for (const char* tool_action : {"toolBrushAction", "toolEraserAction", "toolMixerBrushAction", "toolCloneAction",
                                  "toolHealingBrushAction", "toolDodgeAction"}) {
    require_action(window, tool_action)->trigger();
    live.set_active_layer(red_id);
    canvas->set_selected_layer_ids({red_id});
    canvas->set_primary_color(QColor(0, 0, 255));
    QApplication::processEvents();
    CHECK(layer_count() == 2);
    const auto depth_before = undo_depth();
    const auto rows_before = history_rows();

    // Both keys held show the four-way cursor, not the eyedropper or the source cursor.
    send_key_press(*canvas, Qt::Key_Control);
    send_key_press(*canvas, Qt::Key_Alt, Qt::ControlModifier);
    CHECK(canvas->cursor().shape() == Qt::SizeAllCursor);
    send_key_release(*canvas, Qt::Key_Alt, ctrl_alt);
    send_key_release(*canvas, Qt::Key_Control, Qt::ControlModifier);

    // A click: no copy, no paint, no color pick.
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, ctrl_alt);
    send_mouse(*canvas, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton, ctrl_alt);
    QApplication::processEvents();
    CHECK(layer_count() == 2);
    CHECK(undo_depth() == depth_before);
    CHECK(canvas->primary_color() == QColor(0, 0, 255));
    CHECK(std::as_const(live).find_layer(red_id)->pixels().pixel(6, 6)[0] == 220U);

    // A drag: the copy moves, the original stays.
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, ctrl_alt);
    CHECK(layer_count() == 2);
    send_mouse(*canvas, QEvent::MouseMove, start + QPoint(15, 10), Qt::NoButton, Qt::LeftButton, ctrl_alt);
    QApplication::processEvents();
    CHECK(layer_count() == 3);
    send_mouse(*canvas, QEvent::MouseMove, start + QPoint(30, 20), Qt::NoButton, Qt::LeftButton, ctrl_alt);
    send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(30, 20), Qt::LeftButton, Qt::NoButton, ctrl_alt);
    QApplication::processEvents();
    process_events_for(100);
    std::cout << tool_action << ": layers " << layer_count() << std::endl;
    CHECK(layer_count() == 3);
    const auto* original = std::as_const(live).find_layer(red_id);
    CHECK(original != nullptr);
    if (original != nullptr) {
      CHECK(original->bounds().x == 18);
      CHECK(original->bounds().y == 18);
      CHECK(original->pixels().pixel(6, 6)[0] == 220U);
    }
    const auto active_id = live.active_layer_id();
    CHECK(active_id.has_value() && *active_id != red_id);
    const auto* copy = active_id.has_value() ? std::as_const(live).find_layer(*active_id) : nullptr;
    CHECK(copy != nullptr);
    if (copy != nullptr) {
      CHECK(copy->bounds().x == 48);
      CHECK(copy->bounds().y == 38);
      CHECK(copy->bounds().width == 12);
      CHECK(copy->pixels().pixel(6, 6)[0] == 220U);  // nothing painted on the copy either
    }
    // Both show on the canvas, read with the pointer away so the tool's footprint overlay or
    // center cross is not over the copy.
    send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(QPoint(120, 90)), Qt::NoButton,
               Qt::NoButton, Qt::NoModifier);
    QApplication::processEvents();
    const CanvasGrab grab(*canvas);
    std::cout << tool_action << ": copy shows " << grab.pixel(QPoint(54, 44)).name().toStdString() << std::endl;
    CHECK(color_close(grab.pixel(QPoint(24, 24)), QColor(220, 40, 40), 40));
    CHECK(color_close(grab.pixel(QPoint(54, 44)), QColor(220, 40, 40), 40));
    CHECK(canvas->primary_color() == QColor(0, 0, 255));

    // One undo step, as for the Move tool's Alt-drag: one History row, one undo removes the
    // copy and leaves the original as it was, redo brings the copy back at the drop.
    CHECK(undo_depth() == depth_before + 1U);
    if (first_tool) {  // later tools start with the previous copy's redo row in the panel
      CHECK(history_rows() == rows_before + 1);
    }
    first_tool = false;
    undo_action->trigger();
    QApplication::processEvents();
    CHECK(layer_count() == 2);
    CHECK(undo_depth() == depth_before);
    const auto* restored = std::as_const(live).find_layer(red_id);
    CHECK(restored != nullptr && restored->bounds().x == 18 && restored->bounds().y == 18);
    redo_action->trigger();
    QApplication::processEvents();
    CHECK(layer_count() == 3);
    const auto redone_id = live.active_layer_id();
    const auto* redone = redone_id.has_value() ? std::as_const(live).find_layer(*redone_id) : nullptr;
    CHECK(redone != nullptr && *redone_id != red_id && redone->bounds().x == 48 && redone->bounds().y == 38);
    undo_action->trigger();
    QApplication::processEvents();
    CHECK(layer_count() == 2);
  }

  // Alt pressed after a Ctrl press: the plain move of the original.
  require_action(window, "toolBrushAction")->trigger();
  live.set_active_layer(red_id);
  canvas->set_selected_layer_ids({red_id});
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(15, 10), Qt::NoButton, Qt::LeftButton, ctrl_alt);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(30, 20), Qt::NoButton, Qt::LeftButton, ctrl_alt);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(30, 20), Qt::LeftButton, Qt::NoButton, ctrl_alt);
  QApplication::processEvents();
  process_events_for(100);
  CHECK(layer_count() == 2);
  const auto* moved = std::as_const(live).find_layer(red_id);
  CHECK(moved != nullptr && moved->bounds().x == 48 && moved->bounds().y == 38);
}

// The Alt+right-drag size readout sits in the canvas HUD pill (GitHub issue 422), the
// selection size readout's look: the row just inside the pill's top edge, below the disc, is
// the HUD fill over the white artwork.
void ui_brush_adjust_readout_is_a_hud_pill() {
  patchy::Document document(200, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(200, 200, patchy::PixelFormat::rgba8(), QColor(255, 255, 255)));
  patchy::ui::CanvasWidget canvas;
  canvas.resize(420, 300);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_brush_size(20);
  canvas.set_brush_softness(0);
  canvas.show();
  QApplication::processEvents();
  canvas.set_view_zoom_centered(1.0);
  QApplication::processEvents();
  const QPoint origin(210, 130);
  send_mouse(canvas, QEvent::MouseButtonPress, origin, Qt::RightButton, Qt::RightButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseMove, origin + QPoint(20, 0), Qt::NoButton, Qt::RightButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(canvas.brush_size() == 60);
  const auto image = canvas.grab().toImage();
  save_widget_artifact("issue422_brush_adjust_readout_pill", canvas);
  // Radius 30, the pill's top edge 8 px below the disc, its fill one row further down.
  const auto fill = image.pixelColor(origin + QPoint(0, 30 + 8 + 1));
  const auto hud = patchy::ui::theme().canvas_hud_bg;
  std::cout << "readout fill " << fill.red() << "," << fill.green() << "," << fill.blue() << " hud " << hud.red()
            << "," << hud.green() << "," << hud.blue() << std::endl;
  CHECK(std::abs(fill.red() - hud.red()) <= 24);
  CHECK(std::abs(fill.green() - hud.green()) <= 24);
  CHECK(std::abs(fill.blue() - hud.blue()) <= 24);
  send_mouse(canvas, QEvent::MouseButtonRelease, origin + QPoint(20, 0), Qt::RightButton, Qt::NoButton,
             Qt::AltModifier);
  CHECK(canvas.brush_size() == 60);
}

// The + at the center of the painting tools' cursors is a light core in a dark outline
// (GitHub issue 425), on soft brushes too (it used to take the dashed softness ring's faint
// blue): visible on light and dark artwork.
void ui_brush_cursor_center_cross_is_two_tone() {
  patchy::Document document(64, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Photo", solid_pixels(64, 32, patchy::PixelFormat::rgba8(), QColor(230, 230, 230)));
  patchy::ui::CanvasWidget canvas;
  canvas.resize(512, 256);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();
  canvas.set_view_zoom_centered(1.0);
  QApplication::processEvents();
  const auto at = [&canvas](QPoint document_point) { return canvas.widget_position_for_document_point(document_point); };
  QList<QImage> cursors;
  std::vector<QPoint> hotspots;
  for (const auto tool : {patchy::ui::CanvasTool::Clone, patchy::ui::CanvasTool::Brush,
                          patchy::ui::CanvasTool::Dodge}) {
    canvas.set_tool(tool);
    canvas.set_brush_size(40);
    canvas.set_brush_softness(50);
    if (tool == patchy::ui::CanvasTool::Clone) {
      send_mouse(canvas, QEvent::MouseButtonPress, at(QPoint(8, 8)), Qt::LeftButton, Qt::LeftButton,
                 Qt::AltModifier);
      send_mouse(canvas, QEvent::MouseButtonRelease, at(QPoint(8, 8)), Qt::LeftButton, Qt::NoButton,
                 Qt::AltModifier);
    }
    send_mouse(canvas, QEvent::MouseMove, at(QPoint(40, 16)), Qt::NoButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(canvas.cursor().shape() == Qt::BitmapCursor);
    cursors << canvas.cursor().pixmap().toImage().convertToFormat(QImage::Format_ARGB32);
    hotspots.push_back(canvas.cursor().hotSpot());
  }
  QImage sheet(cursors.front().width() * 3 * 4, cursors.front().height() * 4, QImage::Format_ARGB32);
  sheet.fill(QColor(230, 230, 230));
  QPainter painter(&sheet);
  for (int index = 0; index < cursors.size(); ++index) {
    painter.drawImage(QRect(index * cursors.front().width() * 4, 0, cursors[index].width() * 4,
                            cursors[index].height() * 4),
                      cursors[index]);
  }
  painter.end();
  save_image_artifact("issue425_brush_cursor_center_cross", sheet);
  for (std::size_t index = 0; index < hotspots.size(); ++index) {
    const auto& image = cursors[static_cast<int>(index)];
    const auto hot = hotspots[index];
    const auto light = [&image](QPoint point) {
      const auto color = image.pixelColor(point);
      return color.alpha() >= 240 && color.red() >= 230 && color.green() >= 230 && color.blue() >= 230;
    };
    const auto dark = [&image](QPoint point) {
      const auto color = image.pixelColor(point);
      return color.alpha() >= 200 && color.red() <= 40 && color.green() <= 40 && color.blue() <= 40;
    };
    CHECK(light(hot));
    CHECK(light(hot + QPoint(4, 0)));
    CHECK(light(hot + QPoint(0, -4)));
    CHECK(dark(hot + QPoint(5, 0)));
    CHECK(dark(hot + QPoint(0, 5)));
    CHECK(dark(hot + QPoint(2, 1)));
    CHECK(dark(hot + QPoint(-1, -2)));
  }
}

// The pre-382 Sample All Layers bool still decides the first launch after the update:
// unchecked opens on Current Layer, checked on All Layers, and the new key wins once
// written (GitHub issue 382).
void ui_retouch_sample_layers_migrates_legacy_setting() {
  SettingsValueRestorer token_restorer(QStringLiteral("tools/retouchSampleLayers"));
  SettingsValueRestorer legacy_restorer(QStringLiteral("tools/retouchSampleAllLayers"));
  SettingsValueRestorer ignore_restorer(QStringLiteral("tools/retouchIgnoreAdjustments"));
  patchy::ui::app_settings().remove(QStringLiteral("tools/retouchIgnoreAdjustments"));
  for (const auto legacy : {false, true}) {
    {
      auto settings = patchy::ui::app_settings();
      settings.remove(QStringLiteral("tools/retouchSampleLayers"));
      settings.setValue(QStringLiteral("tools/retouchSampleAllLayers"), legacy);
    }
    patchy::ui::MainWindow window;
    show_window(window);
    const auto expected = legacy ? patchy::SampleLayers::AllLayers : patchy::SampleLayers::CurrentLayer;
    CHECK(require_canvas(window)->retouch_sample_layers() == expected);
    auto* combo = window.findChild<QComboBox*>(QStringLiteral("retouchSampleLayersCombo"));
    CHECK(combo != nullptr);
    if (combo != nullptr) {
      CHECK(combo->currentText() == (legacy ? QStringLiteral("All Layers") : QStringLiteral("Current Layer")));
    }
  }
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* combo = window.findChild<QComboBox*>(QStringLiteral("retouchSampleLayersCombo"));
    CHECK(combo != nullptr && combo->count() == 3);
    if (combo != nullptr) {
      CHECK(combo->itemText(0) == QStringLiteral("Current Layer"));
      CHECK(combo->itemText(1) == QStringLiteral("Current & Below"));
      CHECK(combo->itemText(2) == QStringLiteral("All Layers"));
      combo->setCurrentIndex(1);
      QApplication::processEvents();
    }
    CHECK(require_canvas(window)->retouch_sample_layers() == patchy::SampleLayers::CurrentAndBelow);
    // Ignore Adjustment Layers (GitHub issue 383) is off by default and only enabled
    // for the composite choices.
    auto* ignore = window.findChild<QCheckBox*>(QStringLiteral("retouchIgnoreAdjustmentsCheck"));
    CHECK(ignore != nullptr);
    if (ignore != nullptr && combo != nullptr) {
      CHECK(!ignore->isChecked() && ignore->isEnabled());
      combo->setCurrentIndex(0);
      QApplication::processEvents();
      CHECK(!ignore->isEnabled());
      combo->setCurrentIndex(1);
      QApplication::processEvents();
      CHECK(ignore->isEnabled());
      ignore->setChecked(true);
      QApplication::processEvents();
      CHECK(require_canvas(window)->retouch_ignore_adjustments());
    }
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/retouchIgnoreAdjustments")).toBool());
    CHECK(settings.value(QStringLiteral("tools/retouchSampleLayers")).toString() == QStringLiteral("currentAndBelow"));
    // Older builds read only the bool: Current & Below reads there as All Layers.
    CHECK(settings.value(QStringLiteral("tools/retouchSampleAllLayers")).toBool());
    settings.setValue(QStringLiteral("tools/retouchSampleAllLayers"), false);
  }
  {
    // The new key wins over the bool, and a new document takes the choice.
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(require_canvas(window)->retouch_sample_layers() == patchy::SampleLayers::CurrentAndBelow);
    CHECK(require_canvas(window)->retouch_ignore_adjustments());
    patchy::ui::MainWindowTestAccess::create_default_document(window);
    QApplication::processEvents();
    CHECK(require_canvas(window)->retouch_sample_layers() == patchy::SampleLayers::CurrentAndBelow);
    CHECK(require_canvas(window)->retouch_ignore_adjustments());
  }
}

void ui_spot_healing_click_heals_blemish_on_release() {
  patchy::Document document(48, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(48, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  for (std::int32_t y = 11; y <= 13; ++y) {
    for (std::int32_t x = 15; x <= 17; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 200;
      px[1] = 200;
      px[2] = 200;
    }
  }
  auto& layer = document.add_pixel_layer("Spot", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(192, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::SpotHealing);
  canvas.set_brush_size(12);
  canvas.set_brush_softness(0);
  canvas.set_healing_diffusion(5);
  canvas.show();
  QApplication::processEvents();

  const auto press_point = canvas.widget_position_for_document_point(QPoint(16, 12));
  const auto move_point = canvas.widget_position_for_document_point(QPoint(17, 12));
  send_mouse(canvas, QEvent::MouseButtonPress, press_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, move_point, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  // Solve-on-release pin: nothing may change while the stroke is being drawn.
  CHECK(layer.pixels().pixel(16, 12)[0] == 200);
  send_mouse(canvas, QEvent::MouseButtonRelease, move_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // Uniform surroundings collapse the ring-source heal to the base color
  // exactly: source, rim, and both ring tones all read (40,80,120).
  for (const auto point : {QPoint(15, 11), QPoint(16, 12), QPoint(17, 13)}) {
    const auto* healed = layer.pixels().pixel(point.x(), point.y());
    CHECK(healed[0] == 40 && healed[1] == 80 && healed[2] == 120 && healed[3] == 255);
  }
  const auto* outside = layer.pixels().pixel(30, 12);
  CHECK(outside[0] == 40 && outside[1] == 80 && outside[2] == 120 && outside[3] == 255);
}

void ui_spot_healing_escape_cancels_without_pixel_changes() {
  patchy::Document document(48, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(48, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  auto* blemish = pixels.pixel(16, 12);
  blemish[0] = 200;
  blemish[1] = 200;
  blemish[2] = 200;
  auto& layer = document.add_pixel_layer("Spot", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(192, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::SpotHealing);
  canvas.set_brush_size(12);
  canvas.show();
  QApplication::processEvents();

  const auto press_point = canvas.widget_position_for_document_point(QPoint(16, 12));
  const auto move_point = canvas.widget_position_for_document_point(QPoint(18, 12));
  send_mouse(canvas, QEvent::MouseButtonPress, press_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, move_point, Qt::NoButton, Qt::LeftButton);
  send_key(canvas, Qt::Key_Escape);
  send_mouse(canvas, QEvent::MouseButtonRelease, move_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  const auto* untouched = layer.pixels().pixel(16, 12);
  CHECK(untouched[0] == 200 && untouched[1] == 200 && untouched[2] == 200 && untouched[3] == 255);
}

// A hard rectangular selection through the public snapshot API (the script
// engine's select_region recipe), independent of any marquee gesture.
void select_document_rect(patchy::ui::CanvasWidget& canvas, QRect rect) {
  auto snapshot = canvas.capture_selection_snapshot();
  snapshot.selection = QRegion(rect);
  snapshot.display_region = snapshot.selection;
  snapshot.mask_bounds = QRect();
  snapshot.mask_alpha = QImage();
  canvas.apply_selection_snapshot(snapshot);
  QApplication::processEvents();
}

using RemoveObjectMethod = patchy::ui::CanvasWidget::RemoveObjectMethod;

// Edit > Remove Object (Nearest Edge): the selection is the footprint;
// uniform surroundings collapse the heal to the base color exactly. Repeating
// on the same selection walks the source candidates, a new selection restarts
// the cycle, an explicit attempt pins it, and no selection is a refusal.
void ui_remove_object_heals_selection_and_cycles_sources() {
  patchy::Document document(64, 32, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 32, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  for (std::int32_t y = 14; y <= 17; ++y) {
    for (std::int32_t x = 30; x <= 33; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 200;
      px[1] = 200;
      px[2] = 200;
    }
  }
  auto& layer = document.add_pixel_layer("Object", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 128);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  canvas.set_zoom(2.0);
  QApplication::processEvents();

  select_document_rect(canvas, QRect(28, 12, 8, 8));
  CHECK(canvas.selected_document_region().contains(QPoint(31, 15)));
  CHECK(!canvas.selected_document_region().contains(QPoint(40, 15)));

  const auto first = canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge);
  CHECK(first.applied);
  CHECK(first.method == RemoveObjectMethod::NearestEdge);
  CHECK(first.source_index == 1);
  CHECK(first.source_count >= 2);
  for (const auto point : {QPoint(30, 14), QPoint(31, 15), QPoint(33, 17)}) {
    const auto* healed = layer.pixels().pixel(point.x(), point.y());
    CHECK(healed[0] == 40 && healed[1] == 80 && healed[2] == 120 && healed[3] == 255);
  }
  const auto* outside = layer.pixels().pixel(40, 15);
  CHECK(outside[0] == 40 && outside[1] == 80 && outside[2] == 120 && outside[3] == 255);
  // The selection stays put (Patch Source-mode parity).
  CHECK(canvas.selected_document_region().contains(QPoint(31, 15)));

  const auto second = canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge);
  CHECK(second.applied);
  CHECK(second.source_index == 2);
  CHECK(second.source_count == first.source_count);
  const auto pinned = canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge, 0);
  CHECK(pinned.applied);
  CHECK(pinned.source_index == 1);

  select_document_rect(canvas, QRect(8, 8, 8, 8));
  const auto fresh = canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge);
  CHECK(fresh.applied);
  CHECK(fresh.source_index == 1);

  canvas.clear_selection();
  const auto refused = canvas.remove_object_in_selection();
  CHECK(!refused.applied);
  CHECK(!refused.error.isEmpty());
}

// The heal writer's strip fan-out (selections at or above kHealParallelArea)
// runs while the undo snapshot still shares the layer's copy-on-write pixel
// bytes. The writer must detach on the calling thread before fanning out:
// strips detaching concurrently each copied the bytes while another strip's
// replacement freed them (the September 2026 headless door_reopen.js crash:
// access violations inside the vector copy on several workers, or heap
// corruption at exit). A Document copy stands in for the snapshot; the passes
// repeat so a racy interleaving gets its chances, and every pass must heal the
// marked block back to the base color while the copy keeps its own bytes.
// CONC-05: the sequential heal walk ticks the progress overlay every row, and a tick pumps
// events. Something pumped can copy the document (a render or recovery snapshot), which
// re-shares the layer bytes with the copy; a span taken before the tick then wrote the
// remaining rows into the copy too. A timer copies the document from inside the ticks: every
// copy must keep the bytes it had when it was taken.
void ui_remove_object_sequential_heal_detaches_after_each_tick() {
  EnvironmentVariableRestorer threads("PATCHY_RENDER_SINGLE_THREADED");
  EnvironmentVariableRestorer overlay_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  qputenv("PATCHY_RENDER_SINGLE_THREADED", "1");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", "0");
  patchy::Document document(1024, 768, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer(
      "Object", solid_pixels(1024, 768, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255)));
  for (std::int32_t y = 300; y < 340; ++y) {
    for (std::int32_t x = 400; x < 460; ++x) {
      auto* px = layer.pixels().pixel(x, y);
      px[0] = 230;
      px[1] = 230;
      px[2] = 230;
    }
  }
  const auto layer_id = layer.id();
  const auto layer_bytes = [layer_id](const patchy::Document& from) {
    const auto& pixels = std::as_const(from).find_layer(layer_id)->pixels();
    QByteArray bytes;
    for (int y = 0; y < pixels.height(); ++y) {
      const auto row = pixels.row(y);
      bytes.append(reinterpret_cast<const char*>(row.data()), static_cast<qsizetype>(row.size()));
    }
    return bytes;
  };

  patchy::ui::CanvasWidget canvas;
  canvas.resize(512, 384);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  QApplication::processEvents();
  select_document_rect(canvas, QRect(100, 100, 700, 400));

  struct MidHealCopy {
    std::unique_ptr<patchy::Document> document;
    QByteArray bytes;
  };
  std::vector<MidHealCopy> copies;
  QTimer copier;
  copier.setInterval(2);
  QObject::connect(&copier, &QTimer::timeout, &canvas, [&] {
    if (!canvas.processing_overlay_visible() || copies.size() >= 6U) {
      return;
    }
    auto copy = std::make_unique<patchy::Document>(document);  // shares the layer bytes
    auto bytes = layer_bytes(*copy);
    copies.push_back(MidHealCopy{std::move(copy), std::move(bytes)});
  });
  copier.start();
  const auto result = canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge, 0);
  copier.stop();
  CHECK(result.applied);
  CHECK(copies.size() >= 2U);
  for (const auto& copy : copies) {
    CHECK(layer_bytes(*copy.document) == copy.bytes);
  }
  for (const auto point : {QPoint(400, 300), QPoint(430, 320), QPoint(459, 339)}) {
    const auto* healed = std::as_const(layer).pixels().pixel(point.x(), point.y());
    CHECK(healed[0] == 40 && healed[1] == 80 && healed[2] == 120 && healed[3] == 255);
  }
}

void ui_remove_object_parallel_heal_detaches_shared_pixels() {
  patchy::Document document(1024, 768, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer(
      "Object", solid_pixels(1024, 768, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(512, 384);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  QApplication::processEvents();

  for (int pass = 0; pass < 6; ++pass) {
    for (std::int32_t y = 300; y < 340; ++y) {
      for (std::int32_t x = 400; x < 460; ++x) {
        auto* px = layer.pixels().pixel(x, y);
        px[0] = 230;
        px[1] = 230;
        px[2] = 230;
      }
    }
    const patchy::Document snapshot = document;  // shares the layer bytes like the undo snapshot
    select_document_rect(canvas, QRect(100, 100, 700, 400));  // 280,000 px: the strip path
    const auto result = canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge, 0);
    CHECK(result.applied);
    for (const auto point : {QPoint(400, 300), QPoint(430, 320), QPoint(459, 339)}) {
      const auto* healed = std::as_const(layer).pixels().pixel(point.x(), point.y());
      CHECK(healed[0] == 40 && healed[1] == 80 && healed[2] == 120 && healed[3] == 255);
    }
    const auto* kept = std::as_const(snapshot).find_layer(layer.id())->pixels().pixel(430, 320);
    CHECK(kept[0] == 230 && kept[1] == 230 && kept[2] == 230);
  }
}

// Edit > Remove Object (the content-aware default): on a periodic texture the
// exhaustive exemplar search finds exact source patches, so the marked block
// is restored to the pattern (the default Tone match of 0 leaves the raw
// fill; the tolerance predates that default) and nothing outside the
// selection moves.
void ui_remove_object_content_aware_restores_stripes() {
  constexpr std::int32_t width = 96;
  constexpr std::int32_t height = 48;
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
  const auto stripe = [](std::int32_t x) { return (x / 8) % 2 == 0 ? QColor(30, 60, 200) : QColor(220, 180, 40); };
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      auto* px = pixels.pixel(x, y);
      const auto color = stripe(x);
      px[0] = static_cast<std::uint8_t>(color.red());
      px[1] = static_cast<std::uint8_t>(color.green());
      px[2] = static_cast<std::uint8_t>(color.blue());
    }
  }
  for (std::int32_t y = 14; y <= 29; ++y) {
    for (std::int32_t x = 32; x <= 47; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = px[1] = px[2] = 255;
    }
  }
  auto& layer = document.add_pixel_layer("Stripes", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 128);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  QApplication::processEvents();
  select_document_rect(canvas, QRect(30, 12, 20, 20));

  const auto result = canvas.remove_object_in_selection();
  CHECK(result.applied);
  CHECK(result.method == RemoveObjectMethod::ContentAware);
  CHECK(result.patches > 0);
  for (std::int32_t y = 12; y < 32; ++y) {
    for (std::int32_t x = 30; x < 50; ++x) {
      const auto* px = layer.pixels().pixel(x, y);
      const auto expected = stripe(x);
      CHECK(std::abs(int(px[0]) - expected.red()) <= 8 && std::abs(int(px[1]) - expected.green()) <= 8 &&
            std::abs(int(px[2]) - expected.blue()) <= 8 && px[3] == 255);
    }
  }
  const auto* outside = layer.pixels().pixel(60, 20);
  CHECK(outside[0] == stripe(60).red() && outside[1] == stripe(60).green() && outside[2] == stripe(60).blue());
}

// Finds the open Remove Object dialog (nullptr when none is up).
QDialog* find_remove_object_dialog() {
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QStringLiteral("patchyRemoveObjectDialog")) {
      return qobject_cast<QDialog*>(widget);
    }
  }
  return nullptr;
}

// Edit > Remove Object opens the non-modal dialog at once and fills on a
// worker thread: the preview lands in the layer with no history entry, Reroll
// advances the variation (a fill in flight is cancelled and replaced), a
// settled Tone match / Edge feather value re-runs the fill, Duplicate to New
// Layer copies the current result onto a new hidden layer as its own history
// entry, OK pushes ONE history entry for the fill (Undo restores the object)
// and persists the two settings under their new keys, and Cancel (from the
// Patch options-bar button and from the Patch tool's Enter) leaves the pixels
// and the history untouched. A reopened dialog on the same selection
// continues after the last variation instead of repeating variation 1.
// Every fill runs on an explicit click or a settled value, never per slider
// move (US 8050498; see canvas_widget_spot_healing.cpp).
void ui_remove_object_duplicate_preserves_deep_preview_pixels() {
  using namespace patchy;
  SettingsValueRestorer feather(QStringLiteral("tools/removeObjectFeather"));
  ui::app_settings().setValue(QStringLiteral("tools/removeObjectFeather"), 0);
  for (const auto depth : {BitDepth::UInt16, BitDepth::Float32}) {
    Document document(24, 24, PixelFormat::rgb8());
    document.add_pixel_layer("Source", solid_pixels(24, 24, PixelFormat::rgba8(), QColor(56, 139, 215)));
    convert_document_depth(document, depth);
    const QRect area(9, 9, 5, 5);
    auto& pixels = document.layers().front().pixels();
    for (int y = area.top(); y <= area.bottom(); ++y) {
      for (int x = area.left(); x <= area.right(); ++x) {
        store_pixel(pixels.format(), pixels.pixel(x, y), {130.12F, 5.78F, 20.34F, 255.0F});
      }
    }
    ui::MainWindow window;
    window.add_document_session(std::move(document), QStringLiteral("Deep variation"));
    show_window(window);
    PixelBuffer selection(area.width(), area.height(), PixelFormat::gray8());
    selection.clear(255);
    require_canvas(window)->set_selection_from_coverage(area, selection);
    when_dialog_visible(QStringLiteral("patchyRemoveObjectDialog"), [&](QDialog& dialog) {
      auto* duplicate = dialog.findChild<QPushButton*>(QStringLiteral("removeObjectDuplicateButton"));
      CHECK(duplicate != nullptr);
      for (int i = 0; !duplicate->isEnabled() && i < 400; ++i) process_events_for(25);
      CHECK(duplicate->isEnabled());
      const auto& doc = std::as_const(ui::MainWindowTestAccess::document(window));
      const PixelBuffer preview = doc.layers().front().pixels();
      duplicate->click();
      CHECK(doc.layers().size() == 2);
      const auto& copy = doc.layers().back().pixels();
      CHECK(copy.format() == preview.format());
      CHECK(copy.format().bit_depth == depth);
      const auto count = bytes_per_pixel(copy.format());
      for (int y = 0; y < doc.height(); ++y) {
        for (int x = 0; x < doc.width(); ++x) {
          if (area.contains(x, y)) {
            CHECK(std::memcmp(copy.pixel(x, y), preview.pixel(x, y), count) == 0);
          } else {
            CHECK(pixel_alpha_at(copy, x, y) == 0.0F);
          }
        }
      }
      dialog.reject();
    });
    require_action(window, "editRemoveObjectAction")->trigger();
  }
}

void ui_remove_object_dialog_previews_rerolls_and_is_undoable() {
  SettingsValueRestorer tone_restorer(QStringLiteral("tools/removeObjectToneMatch"));
  SettingsValueRestorer feather_restorer(QStringLiteral("tools/removeObjectFeather"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("tools/removeObjectToneMatch"));
    settings.remove(QStringLiteral("tools/removeObjectFeather"));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = active.has_value() ? document.find_layer(*active) : nullptr;
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto layer_id = layer->id();
  // A dark block on the white background is the object; the fill heals it.
  for (std::int32_t y = 30; y < 50; ++y) {
    for (std::int32_t x = 30; x < 50; ++x) {
      auto* px = layer->pixels().pixel(x, y);
      px[0] = px[1] = px[2] = 20;
      px[3] = 255;
    }
  }
  canvas->document_changed();
  const auto object_pixel = [&] {
    const auto* found = document.find_layer(layer_id);
    return found != nullptr ? std::as_const(*found).pixels().pixel(40, 40)[0] : -1;
  };
  CHECK(object_pixel() == 20);
  const auto layer_count = [&] { return document.layers().size(); };
  const auto initial_layers = layer_count();

  canvas->set_tool(patchy::ui::CanvasTool::Marquee);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(26, 26)),
       canvas->widget_position_for_document_point(QPoint(54, 54)));
  QApplication::processEvents();
  CHECK(canvas->has_selection());

  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  // The dialog shows at once while the first fill runs on a worker; the
  // driver re-arms until it is up, and waits for each result (OK enabled)
  // with a deadline so a stuck worker fails the CHECKs instead of hanging.
  int driver_tries = 0;
  std::function<void(std::function<void(QDialog&)>)> when_dialog_ready;
  when_dialog_ready = [&](std::function<void(QDialog&)> body) {
    driver_tries = 0;
    auto poll = std::make_shared<std::function<void()>>();
    // `body` CHECKs: guarded keeps a failure from crossing Qt's event dispatch.
    *poll = guarded([&, body = std::move(body), poll]() {
      auto* dialog = find_remove_object_dialog();
      if (dialog == nullptr || !dialog->isVisible()) {
        if (++driver_tries < 500) {
          QTimer::singleShot(10, *poll);
        }
        return;
      }
      body(*dialog);
    });
    QTimer::singleShot(10, *poll);
  };
  const auto wait_for_result = [](QDialog& dialog) {
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    auto* ok = buttons != nullptr ? buttons->button(QDialogButtonBox::Ok) : nullptr;
    auto* label = dialog.findChild<QLabel*>(QStringLiteral("removeObjectVariationLabel"));
    for (int i = 0; i < 400; ++i) {
      if (ok != nullptr && ok->isEnabled() && label != nullptr && !label->text().isEmpty()) {
        return true;
      }
      process_events_for(25);
    }
    return false;
  };
  const auto variation_text = [](QDialog& dialog) {
    auto* label = dialog.findChild<QLabel*>(QStringLiteral("removeObjectVariationLabel"));
    return label != nullptr ? label->text() : QString();
  };
  bool saw_dialog = false;
  bool dialog_non_modal = false;
  bool first_result = false;
  bool preview_had_no_history = false;
  bool preview_healed = false;
  QString first_label;
  bool reroll_result = false;
  QString rerolled_label;
  bool duplicate_added_hidden_layer = false;
  bool duplicate_pushed_history = false;
  bool settled_result = false;
  when_dialog_ready([&](QDialog& dialog) {
    saw_dialog = true;
    dialog_non_modal = !dialog.isModal() && dialog.windowModality() == Qt::NonModal;
    first_result = wait_for_result(dialog);
    preview_had_no_history = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth;
    preview_healed = object_pixel() > 200;
    first_label = variation_text(dialog);
    auto* reroll = dialog.findChild<QPushButton*>(QStringLiteral("removeObjectRerollButton"));
    if (reroll != nullptr) {
      reroll->click();
      reroll_result = wait_for_result(dialog);
    }
    rerolled_label = variation_text(dialog);
    auto* duplicate = dialog.findChild<QPushButton*>(QStringLiteral("removeObjectDuplicateButton"));
    if (duplicate != nullptr) {
      duplicate->click();
      QApplication::processEvents();
      duplicate_pushed_history = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1;
      for (const auto& candidate : document.layers()) {
        if (candidate.name() == "Remove Object variation 2" && !candidate.visible()) {
          duplicate_added_hidden_layer = true;
        }
      }
    }
    // Settled spin values re-run the fill once each (coalesced by the settle
    // timer); the second change cancels the first's fill in flight.
    auto* tone = dialog.findChild<QSpinBox*>(QStringLiteral("removeObjectToneMatchSpin"));
    auto* feather = dialog.findChild<QSpinBox*>(QStringLiteral("removeObjectFeatherSpin"));
    if (tone != nullptr && feather != nullptr) {
      tone->setValue(40);
      process_events_for(300);
      feather->setValue(3);
      settled_result = wait_for_result(dialog);
    }
    dialog.accept();
  });
  require_action(window, "editRemoveObjectAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(dialog_non_modal);
  CHECK(first_result);
  CHECK(preview_had_no_history);
  CHECK(preview_healed);
  CHECK(first_label == QStringLiteral("Variation 1"));
  CHECK(reroll_result);
  CHECK(rerolled_label == QStringLiteral("Variation 2"));
  CHECK(duplicate_pushed_history);
  CHECK(duplicate_added_hidden_layer);
  CHECK(layer_count() == initial_layers + 1);
  CHECK(settled_result);
  CHECK(find_remove_object_dialog() == nullptr);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  CHECK(object_pixel() > 200);
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/removeObjectToneMatch")).toInt() == 40);
    CHECK(settings.value(QStringLiteral("tools/removeObjectFeather")).toInt() == 3);
  }
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(object_pixel() == 20);
  CHECK(layer_count() == initial_layers + 1);  // the duplicate is its own entry
  // Undo restored the selection it ran against.
  CHECK(canvas->has_selection());

  // The Patch options-bar button opens the same dialog, remembering the
  // settings and continuing the variations (the last shown was 2, so this
  // one opens on 3); Cancel restores the object with no history entry.
  canvas->set_tool(patchy::ui::CanvasTool::PatchTool);
  QApplication::processEvents();
  auto* button = window.findChild<QPushButton*>(QStringLiteral("patchRemoveObjectButton"));
  CHECK(button != nullptr);
  bool remembered = false;
  bool cancelled_dialog = false;
  QString continued_label;
  when_dialog_ready([&](QDialog& dialog) {
    auto* tone = dialog.findChild<QSpinBox*>(QStringLiteral("removeObjectToneMatchSpin"));
    auto* feather = dialog.findChild<QSpinBox*>(QStringLiteral("removeObjectFeatherSpin"));
    remembered = tone != nullptr && feather != nullptr && tone->value() == 40 && feather->value() == 3;
    (void)wait_for_result(dialog);
    continued_label = variation_text(dialog);
    cancelled_dialog = true;
    dialog.reject();
  });
  if (button != nullptr) {
    button->click();
    QApplication::processEvents();
  }
  CHECK(cancelled_dialog);
  CHECK(remembered);
  CHECK(continued_label == QStringLiteral("Variation 3"));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(object_pixel() == 20);

  // Enter with the Patch tool (outline, no drag) asks the window for the
  // dialog too; cancelling while the fill is still in flight is safe.
  bool enter_opened = false;
  when_dialog_ready([&](QDialog& dialog) {
    enter_opened = true;
    dialog.reject();
  });
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(enter_opened);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(object_pixel() == 20);

  // A different selection starts the variations over.
  canvas->set_tool(patchy::ui::CanvasTool::Marquee);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(70, 70)),
       canvas->widget_position_for_document_point(QPoint(90, 90)));
  QApplication::processEvents();
  QString fresh_label;
  when_dialog_ready([&](QDialog& dialog) {
    (void)wait_for_result(dialog);
    fresh_label = variation_text(dialog);
    dialog.reject();
  });
  require_action(window, "editRemoveObjectAction")->trigger();
  QApplication::processEvents();
  CHECK(fresh_label == QStringLiteral("Variation 1"));
}

// GitHub #612: after Duplicate to New Layer the status label reads the short
// 'Copied to "<layer>"', and no status text, however long, crops the Tone match
// and Edge feather rows: the dialog grows to fit its wrapped label (also after
// it is made narrower) and every row keeps its full height inside the dialog.
// The dialog after the duplicate lands as ui_remove_object_dialog_after_duplicate.
void ui_remove_object_dialog_status_never_crops_rows() {
  SettingsValueRestorer tone_restorer(QStringLiteral("tools/removeObjectToneMatch"));
  SettingsValueRestorer feather_restorer(QStringLiteral("tools/removeObjectFeather"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Marquee);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(26, 26)),
       canvas->widget_position_for_document_point(QPoint(54, 54)));
  QApplication::processEvents();
  CHECK(canvas->has_selection());

  static constexpr std::array<const char*, 6> kRowWidgets{
      "removeObjectToneMatchSlider", "removeObjectToneMatchSpin", "removeObjectFeatherSlider",
      "removeObjectFeatherSpin",     "removeObjectRerollButton",  "removeObjectDuplicateButton"};
  // The row heights at the dialog's opening size (its preferred layout).
  std::array<int, kRowWidgets.size()> opening_heights{};
  // Every row widget sits fully inside the dialog at no less than its opening
  // height, the status label gets the height its wrapped text needs at its
  // width, and nothing overlaps the label.
  const auto rows_fit = [&opening_heights](QDialog& dialog, const char* when) {
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("removeObjectStatusLabel"));
    if (status == nullptr) {
      std::cerr << when << ": no status label\n";
      return false;
    }
    const auto status_rect = QRect(status->mapTo(&dialog, QPoint(0, 0)), status->size());
    bool ok = true;
    if (status->height() < status->heightForWidth(status->width())) {
      std::cerr << when << ": status label " << status->height() << " px tall, needs "
                << status->heightForWidth(status->width()) << "\n";
      ok = false;
    }
    if (!dialog.rect().contains(status_rect)) {
      std::cerr << when << ": status label leaves the dialog\n";
      ok = false;
    }
    for (std::size_t i = 0; i < kRowWidgets.size(); ++i) {
      const auto* name = kRowWidgets[i];
      auto* widget = dialog.findChild<QWidget*>(QString::fromLatin1(name));
      if (widget == nullptr || !widget->isVisible()) {
        std::cerr << when << ": " << name << " missing or hidden\n";
        ok = false;
        continue;
      }
      const auto rect = QRect(widget->mapTo(&dialog, QPoint(0, 0)), widget->size());
      const auto min_height = opening_heights[i];
      if (min_height <= 0 || rect.height() < min_height || !dialog.rect().contains(rect) ||
          rect.intersects(status_rect)) {
        std::cerr << when << ": " << name << " cropped (" << rect.height() << " px of " << min_height
                  << ", y " << rect.y() << ", label y " << status_rect.y() << ")\n";
        ok = false;
      }
    }
    return ok;
  };

  bool saw_dialog = false;
  bool got_result = false;
  QString copied_text;
  bool fits_after_duplicate = false;
  bool fits_long_text = false;
  bool fits_narrow = false;
  int driver_tries = 0;
  auto poll = std::make_shared<std::function<void()>>();
  *poll = [&, poll]() {
    auto* dialog = find_remove_object_dialog();
    if (dialog == nullptr || !dialog->isVisible()) {
      if (++driver_tries < 500) {
        QTimer::singleShot(10, *poll);
      }
      return;
    }
    saw_dialog = true;
    auto* duplicate = dialog->findChild<QPushButton*>(QStringLiteral("removeObjectDuplicateButton"));
    for (int i = 0; i < 400 && duplicate != nullptr && !duplicate->isEnabled(); ++i) {
      process_events_for(25);
    }
    got_result = duplicate != nullptr && duplicate->isEnabled();
    for (std::size_t i = 0; i < kRowWidgets.size(); ++i) {
      if (auto* widget = dialog->findChild<QWidget*>(QString::fromLatin1(kRowWidgets[i])); widget != nullptr) {
        opening_heights[i] = widget->height();
      }
    }
    auto* status = dialog->findChild<QLabel*>(QStringLiteral("removeObjectStatusLabel"));
    if (got_result && status != nullptr) {
      duplicate->click();
      process_events_for(100);
      copied_text = status->text();
      save_widget_artifact("ui_remove_object_dialog_after_duplicate", *dialog);
      fits_after_duplicate = rows_fit(*dialog, "after duplicate");
      // A long layer name or a long translation wraps to several lines.
      status->setText(QStringLiteral("Copied to \"%1\"").arg(QString(QStringLiteral("long layer name ")).repeated(12)));
      process_events_for(100);
      save_widget_artifact("ui_remove_object_dialog_long_status", *dialog);
      fits_long_text = rows_fit(*dialog, "long status");
      dialog->resize(dialog->minimumWidth(), dialog->height());
      process_events_for(100);
      fits_narrow = rows_fit(*dialog, "narrow");
    }
    dialog->reject();
  };
  QTimer::singleShot(10, *poll);
  require_action(window, "editRemoveObjectAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(got_result);
  CHECK(copied_text == QStringLiteral("Copied to \"Remove Object variation 1\""));
  CHECK(fits_after_duplicate);
  CHECK(fits_long_text);
  CHECK(fits_narrow);
}

// Issue #23's banner (tests/remove_object_fixture.hpp) through the canvas
// command: the content-aware fill of the "1" stays as dark as the band and
// keeps the grungy stripe (the tone match reads only the fill's own hole
// cells), variations 2 and 3 are different fills that are each reproducible,
// Tone match 0 is the raw fill, and Edge feather softens the write outward
// past the selection. Before/after frames land in the artifact folder for a
// look (ui_remove_object_banner_*).
void ui_remove_object_banner_variations_tone_and_feather() {
  const auto fixture = patchy::test::make_banner_fixture();
  patchy::Document document(fixture.width, fixture.height, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(fixture.width, fixture.height, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < fixture.height; ++y) {
    std::memcpy(pixels.row(y).data(), fixture.pixel(0, y), static_cast<std::size_t>(fixture.width) * 4U);
  }
  const auto original = pixels;
  auto& layer = document.add_pixel_layer("Banner", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(fixture.width * 2 + 8, fixture.height * 2 + 8);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  canvas.set_zoom(2.0);
  QApplication::processEvents();
  save_widget_artifact("ui_remove_object_banner_before", canvas);
  const QRect hole(fixture.hole_x, fixture.hole_y, fixture.hole_width, fixture.hole_height);
  select_document_rect(canvas, hole);

  const auto reset = [&] {
    layer.set_pixels(original);
    canvas.document_changed();
  };
  const auto run = [&](int attempt, int tone_match, int feather) {
    reset();
    patchy::ui::CanvasWidget::RemoveObjectOptions options;
    options.attempt = attempt;
    options.tone_match = tone_match;
    options.feather = feather;
    const auto result = canvas.remove_object_in_selection(options);
    CHECK(result.applied);
    CHECK(result.method == patchy::ui::CanvasWidget::RemoveObjectMethod::ContentAware);
    CHECK(result.attempt == std::max(0, attempt));
    return std::as_const(layer).pixels();
  };
  const auto differing = [&](const patchy::PixelBuffer& a, const patchy::PixelBuffer& b, bool inside_hole) {
    std::int64_t count = 0;
    for (std::int32_t y = 0; y < fixture.height; ++y) {
      for (std::int32_t x = 0; x < fixture.width; ++x) {
        if (hole.contains(QPoint(x, y)) != inside_hole) {
          continue;
        }
        if (std::memcmp(a.pixel(x, y), b.pixel(x, y), 4U) != 0) {
          ++count;
        }
      }
    }
    return count;
  };
  const auto band_mean = [&](const patchy::PixelBuffer& image, bool stripe_rows) {
    double sum = 0.0;
    std::int32_t count = 0;
    for (std::int32_t y = hole.top(); y <= hole.bottom(); ++y) {
      if (fixture.in_stripe(y) != stripe_rows) {
        continue;
      }
      for (std::int32_t x = hole.left(); x <= hole.right(); ++x) {
        const auto* px = image.pixel(x, y);
        sum += (px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8;
        ++count;
      }
    }
    return sum / std::max(1, count);
  };

  const auto first = run(0, 100, 0);
  save_widget_artifact("ui_remove_object_banner_variation_1", canvas);
  CHECK(std::abs(band_mean(first, false) - fixture.band_value) <= 12.0);
  CHECK(band_mean(first, true) - band_mean(first, false) >= 0.5 * (fixture.stripe_value - fixture.band_value));
  CHECK(differing(first, original, false) == 0);
  const auto identical = [&](const patchy::PixelBuffer& a, const patchy::PixelBuffer& b) {
    return differing(a, b, true) == 0 && differing(a, b, false) == 0;
  };
  CHECK(identical(run(0, 100, 0), first));

  const auto second = run(1, 100, 0);
  save_widget_artifact("ui_remove_object_banner_variation_2", canvas);
  CHECK(differing(second, first, true) > 0);
  CHECK(differing(second, original, false) == 0);
  CHECK(identical(run(1, 100, 0), second));
  const auto third = run(2, 100, 0);
  save_widget_artifact("ui_remove_object_banner_variation_3", canvas);
  CHECK(differing(third, second, true) > 0);
  CHECK(differing(third, first, true) > 0);
  CHECK(std::abs(band_mean(second, false) - fixture.band_value) <= 20.0);
  CHECK(std::abs(band_mean(third, false) - fixture.band_value) <= 20.0);

  // Tone match 0 is the raw exemplar fill; 100 moves some hole pixels.
  const auto raw = run(0, 0, 0);
  save_widget_artifact("ui_remove_object_banner_tone_off", canvas);
  CHECK(differing(raw, first, true) > 0);
  CHECK(differing(raw, original, false) == 0);
  CHECK(std::abs(band_mean(raw, false) - fixture.band_value) <= 12.0);

  // Edge feather writes a soft skirt past the selection; without it nothing
  // outside the selection moves.
  const auto feathered = run(0, 100, 4);
  save_widget_artifact("ui_remove_object_banner_feather_4", canvas);
  CHECK(differing(feathered, original, false) > 0);
  const QRect skirt = hole.adjusted(-12, -12, 12, 12);
  bool skirt_only = true;
  for (std::int32_t y = 0; y < fixture.height && skirt_only; ++y) {
    for (std::int32_t x = 0; x < fixture.width; ++x) {
      if (!skirt.contains(QPoint(x, y)) && std::memcmp(feathered.pixel(x, y), original.pixel(x, y), 4U) != 0) {
        skirt_only = false;
        break;
      }
    }
  }
  CHECK(skirt_only);
  canvas.clear_selection();
}

// Draws the Patch tool's freehand outline as a rectangle-ish loop and returns
// with the selection committed.
void draw_patch_outline(patchy::ui::CanvasWidget& canvas, QPoint top_left, QPoint bottom_right) {
  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(top_left), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(bottom_right.x(), top_left.y())), Qt::NoButton,
             Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(bottom_right), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(top_left.x(), bottom_right.y())), Qt::NoButton,
             Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(top_left.x(), bottom_right.y())),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

void drag_patch_region(patchy::ui::CanvasWidget& canvas, QPoint from, QPoint to) {
  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(from), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint((from.x() + to.x()) / 2, to.y())), Qt::NoButton,
             Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(to), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(to), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

void ui_patch_tool_source_drag_heals_region_on_release() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  for (std::int32_t y = 8; y <= 11; ++y) {
    for (std::int32_t x = 8; x <= 11; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 220;
      px[1] = 220;
      px[2] = 220;
    }
  }
  auto& layer = document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(5, 5), QPoint(14, 15));
  CHECK(canvas.selected_document_rect().has_value());
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));

  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(10, 10)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(26, 10)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(42, 10)), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  // One-shot-on-release pin: the drag previews but never writes.
  CHECK(layer.pixels().pixel(8, 8)[0] == 220);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(42, 10)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // The dragged-to area and every ring tone read the uniform base, so the
  // healed region collapses to the base color exactly.
  for (const auto point : {QPoint(8, 8), QPoint(10, 10), QPoint(11, 11)}) {
    const auto* healed = layer.pixels().pixel(point.x(), point.y());
    CHECK(healed[0] == 40 && healed[1] == 80 && healed[2] == 120 && healed[3] == 255);
  }
  // Source mode keeps the selection at the original region.
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));
  CHECK(!canvas.selected_document_region().contains(QPoint(42, 10)));
  // The dragged-to area itself is untouched.
  const auto* source_area = layer.pixels().pixel(42, 10);
  CHECK(source_area[0] == 40 && source_area[1] == 80 && source_area[2] == 120 && source_area[3] == 255);
}

// A patch over a soft edge against transparency, dragged to a transparent spot (desk card
// local-039 follow-up): alpha joins the healing membrane, so the edge continues through the
// patched region in its own color instead of the region turning transparent.
void ui_patch_tool_keeps_soft_edges_against_transparency() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  for (std::int32_t y = 0; y < 24; ++y) {
    for (std::int32_t x = 0; x <= 34; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 220;
      px[1] = 40;
      px[2] = 30;
      px[3] = static_cast<std::uint8_t>(x < 26 ? 255 : (34 - x) * 255 / 8);
    }
  }
  auto& layer = document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(26, 6), QPoint(33, 16));
  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(30, 11)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(40, 11)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(50, 11)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(50, 11)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  for (std::int32_t x = 26; x <= 33; ++x) {
    const auto* healed = layer.pixels().pixel(x, 11);
    std::printf("[probe] patch %d=(%d,%d,%d,%d)\n", x, healed[0], healed[1], healed[2], healed[3]);
    if (healed[3] >= 64U) {
      CHECK(std::abs(healed[0] - 220) <= 8 && std::abs(healed[1] - 40) <= 8 && std::abs(healed[2] - 30) <= 8);
    }
  }
  CHECK(layer.pixels().pixel(27, 11)[3] > 128U);
  CHECK(layer.pixels().pixel(31, 11)[3] > 32U);
}

// Picture for the desk card (local-039 follow-up): Smudge, Sharpen, Healing Brush, Spot Healing
// and Patch at a red disc's edge against transparency, composited over light gray, 3x. Panels
// left to right; the hard disc for Smudge and Healing, a soft-edged disc for the others.
void ui_retouch_tools_transparent_edge_gallery() {
  static constexpr int kDiscWidth = 96;
  static constexpr int kDiscHeight = 72;
  static constexpr int kScale = 3;
  struct DiscScene {
    std::unique_ptr<patchy::Document> document;
    patchy::LayerId layer_id{0};
    std::unique_ptr<patchy::ui::CanvasWidget> canvas;
  };
  const auto make_disc = [](bool soft) {
    DiscScene scene;
    scene.document = std::make_unique<patchy::Document>(kDiscWidth, kDiscHeight, patchy::PixelFormat::rgba8());
    auto pixels = solid_pixels(kDiscWidth, kDiscHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
    for (std::int32_t y = 0; y < kDiscHeight; ++y) {
      for (std::int32_t x = 0; x < kDiscWidth; ++x) {
        const auto distance = std::hypot(static_cast<double>(x - 44), static_cast<double>(y - 36));
        const auto alpha = soft ? std::clamp((30.0 - distance) / 8.0, 0.0, 1.0) : (distance <= 26.0 ? 1.0 : 0.0);
        if (alpha > 0.0) {
          auto* px = pixels.pixel(x, y);
          px[0] = 220;
          px[1] = 40;
          px[2] = 30;
          px[3] = static_cast<std::uint8_t>(std::lround(alpha * 255.0));
        }
      }
    }
    scene.layer_id = scene.document->add_pixel_layer("Paint Layer", std::move(pixels)).id();
    scene.canvas = std::make_unique<patchy::ui::CanvasWidget>();
    scene.canvas->resize(kDiscWidth * 4, kDiscHeight * 4);
    scene.canvas->set_document(scene.document.get());
    scene.canvas->set_brush_softness(0);
    scene.canvas->set_brush_opacity(100);
    scene.canvas->set_brush_flow(100);
    scene.canvas->show();
    QApplication::processEvents();
    return scene;
  };
  const auto alt_click = [](DiscScene& scene, QPoint point) {
    const auto source = scene.canvas->widget_position_for_document_point(point);
    send_mouse(*scene.canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
    send_mouse(*scene.canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  };
  std::vector<DiscScene> panels;
  {
    auto scene = make_disc(false);
    scene.canvas->set_tool(patchy::ui::CanvasTool::Smudge);
    scene.canvas->set_smudge_strength(75);
    scene.canvas->set_brush_size(14);
    scene.canvas->set_brush_opacity(60);
    drag_document_pixel_centers(*scene.canvas, {QPoint(50, 26), QPoint(90, 26)}, 12);
    drag_document_pixel_centers(*scene.canvas, {QPoint(92, 46), QPoint(54, 46)}, 12);
    panels.push_back(std::move(scene));
  }
  {
    auto scene = make_disc(true);
    scene.canvas->set_tool(patchy::ui::CanvasTool::SharpenBrush);
    scene.canvas->set_brush_size(20);
    scene.canvas->set_local_adjustment_strength(100);
    for (int pass = 0; pass < 3; ++pass) {
      drag_document_pixel_centers(*scene.canvas, {QPoint(66, 10), QPoint(74, 36), QPoint(66, 62)}, 12);
    }
    panels.push_back(std::move(scene));
  }
  {
    auto scene = make_disc(false);
    scene.canvas->set_tool(patchy::ui::CanvasTool::Healing);
    scene.canvas->set_brush_size(12);
    alt_click(scene, QPoint(36, 36));
    drag_document_pixel_centers(*scene.canvas, {QPoint(64, 36), QPoint(88, 36)}, 12);
    panels.push_back(std::move(scene));
  }
  {
    auto scene = make_disc(true);
    scene.canvas->set_tool(patchy::ui::CanvasTool::SpotHealing);
    scene.canvas->set_brush_size(14);
    drag_document_pixel_centers(*scene.canvas, {QPoint(70, 36), QPoint(71, 36)}, 4);
    panels.push_back(std::move(scene));
  }
  {
    auto scene = make_disc(true);
    scene.canvas->set_tool(patchy::ui::CanvasTool::PatchTool);
    scene.canvas->set_zoom(4.0);
    QApplication::processEvents();
    draw_patch_outline(*scene.canvas, QPoint(62, 30), QPoint(76, 44));
    const auto to_widget = [&scene](QPoint point) { return scene.canvas->widget_position_for_document_point(point); };
    send_mouse(*scene.canvas, QEvent::MouseButtonPress, to_widget(QPoint(69, 37)), Qt::LeftButton, Qt::LeftButton);
    send_mouse(*scene.canvas, QEvent::MouseMove, to_widget(QPoint(78, 50)), Qt::NoButton, Qt::LeftButton);
    send_mouse(*scene.canvas, QEvent::MouseMove, to_widget(QPoint(86, 62)), Qt::NoButton, Qt::LeftButton);
    send_mouse(*scene.canvas, QEvent::MouseButtonRelease, to_widget(QPoint(86, 62)), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    panels.push_back(std::move(scene));
  }

  constexpr int kGap = 8;
  const auto panel_width = kDiscWidth * kScale;
  QImage picture(static_cast<int>(panels.size()) * (panel_width + kGap) - kGap, kDiscHeight * kScale,
                 QImage::Format_RGB32);
  picture.fill(qRgb(255, 255, 255));
  for (std::size_t index = 0; index < panels.size(); ++index) {
    const auto* layer = panels[index].document->find_layer(panels[index].layer_id);
    CHECK(layer != nullptr);
    const auto bounds = layer->bounds();
    const auto origin_x = static_cast<int>(index) * (panel_width + kGap);
    for (int y = 0; y < kDiscHeight; ++y) {
      for (int x = 0; x < kDiscWidth; ++x) {
        std::array<int, 4> value{0, 0, 0, 0};
        if (x >= bounds.x && y >= bounds.y && x < bounds.x + bounds.width && y < bounds.y + bounds.height) {
          const auto* px = layer->pixels().pixel(x - bounds.x, y - bounds.y);
          value = {px[0], px[1], px[2], px[3]};
        }
        const auto mix = [&value](std::size_t channel) {
          return (value[channel] * value[3] + 224 * (255 - value[3]) + 127) / 255;
        };
        const auto color = qRgb(mix(0), mix(1), mix(2));
        for (int dy = 0; dy < kScale; ++dy) {
          for (int dx = 0; dx < kScale; ++dx) {
            picture.setPixel(origin_x + x * kScale + dx, y * kScale + dy, color);
          }
        }
      }
    }
  }
  save_image_artifact("ui_retouch_tools_transparent_edge_gallery", picture);
}

void ui_patch_tool_destination_mode_copies_detail_and_moves_selection() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  auto* dot = pixels.pixel(10, 10);
  dot[0] = 90;
  dot[1] = 130;
  dot[2] = 170;
  auto& layer = document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.set_patch_tool_mode(patchy::ui::CanvasWidget::PatchToolMode::Destination);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(6, 6), QPoint(15, 15));
  drag_patch_region(canvas, QPoint(10, 10), QPoint(42, 10));

  // The copy lands healed at the drop point: uniform surroundings on both
  // sides make the detail transfer exact.
  const auto* dropped = layer.pixels().pixel(42, 10);
  CHECK(dropped[0] == 90 && dropped[1] == 130 && dropped[2] == 170 && dropped[3] == 255);
  // The original region is untouched and the selection followed the drop.
  const auto* original = layer.pixels().pixel(10, 10);
  CHECK(original[0] == 90 && original[1] == 130 && original[2] == 170 && original[3] == 255);
  CHECK(canvas.selected_document_region().contains(QPoint(42, 10)));
  CHECK(!canvas.selected_document_region().contains(QPoint(10, 10)));
}

void ui_patch_tool_transparent_blends_texture_only() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  for (std::int32_t y = 0; y < 24; ++y) {
    for (std::int32_t x = 36; x < 64; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 90;
      px[1] = 60;
      px[2] = 30;
    }
  }
  auto* dot = pixels.pixel(42, 10);
  dot[0] = 140;
  dot[1] = 110;
  dot[2] = 80;
  auto& layer = document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.set_patch_tool_transparent(true);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(6, 6), QPoint(15, 15));
  drag_patch_region(canvas, QPoint(10, 10), QPoint(42, 10));

  // Transparent transfers only the source's high-pass detail over the
  // destination: the dot adds (almost all of) its +50 offset onto the base -
  // the box-blurred local mean absorbs a sliver - and flat source areas stay
  // within a couple of levels of the untouched base.
  const auto* textured = layer.pixels().pixel(10, 10);
  CHECK(std::abs(static_cast<int>(textured[0]) - 90) <= 3);
  CHECK(std::abs(static_cast<int>(textured[1]) - 130) <= 3);
  CHECK(std::abs(static_cast<int>(textured[2]) - 170) <= 3);
  CHECK(textured[3] == 255);
  const auto* flat = layer.pixels().pixel(12, 12);
  CHECK(std::abs(static_cast<int>(flat[0]) - 40) <= 3);
  CHECK(std::abs(static_cast<int>(flat[1]) - 80) <= 3);
  CHECK(std::abs(static_cast<int>(flat[2]) - 120) <= 3);
  CHECK(flat[3] == 255);
}

void ui_patch_tool_click_inside_is_noop_and_escape_cancels() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  auto* marker = pixels.pixel(10, 10);
  marker[0] = 220;
  auto& layer = document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(6, 6), QPoint(15, 15));
  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };

  // A click inside the selection is a no-op that keeps the selection.
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(10, 10)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(10, 10)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(layer.pixels().pixel(10, 10)[0] == 220);
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));

  // Escape mid-drag discards the gesture without writing.
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(10, 10)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(42, 10)), Qt::NoButton, Qt::LeftButton);
  send_key(canvas, Qt::Key_Escape);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(42, 10)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(layer.pixels().pixel(10, 10)[0] == 220);
  const auto* drop_area = layer.pixels().pixel(42, 10);
  CHECK(drop_area[0] == 40 && drop_area[1] == 80 && drop_area[2] == 120 && drop_area[3] == 255);
}

// Enter with a Patch outline and no drag is the automatic heal (Remove
// Object) of the drawn region.
void ui_patch_tool_enter_removes_object() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  for (std::int32_t y = 9; y <= 11; ++y) {
    for (std::int32_t x = 9; x <= 11; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 220;
      px[1] = 220;
      px[2] = 220;
    }
  }
  auto& layer = document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(6, 6), QPoint(15, 15));
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));
  CHECK(layer.pixels().pixel(10, 10)[0] == 220);
  send_key(canvas, Qt::Key_Return);
  QApplication::processEvents();
  const auto* healed = layer.pixels().pixel(10, 10);
  CHECK(healed[0] == 40 && healed[1] == 80 && healed[2] == 120 && healed[3] == 255);
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));
}

// Destination mode dropped onto strongly contrasting content: the membrane
// must shift the copied texture to the drop area's tone (uniform boundary
// offsets solve to a constant), never emit unbounded per-pixel values.
void ui_patch_tool_destination_onto_contrast_adapts_tone() {
  patchy::Document document(128, 64, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(128, 64, patchy::PixelFormat::rgba8(), QColor(230, 150, 60, 255));
  for (std::int32_t y = 0; y < 64; ++y) {
    for (std::int32_t x = 64; x < 128; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 20;
      px[1] = 40;
      px[2] = 90;
    }
  }
  auto& layer = document.add_pixel_layer("Contrast", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(300, 160);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.set_patch_tool_mode(patchy::ui::CanvasWidget::PatchToolMode::Destination);
  canvas.show();
  canvas.set_zoom(2.0);
  QApplication::processEvents();

  draw_patch_outline(canvas, QPoint(8, 8), QPoint(28, 28));
  drag_patch_region(canvas, QPoint(18, 18), QPoint(90, 40));
  save_widget_artifact("ui_patch_destination_contrast_after", canvas);

  // The copy carries the orange region's (flat) texture with a constant
  // boundary offset onto the blue side, so interior drop pixels must land on
  // the blue base tone.
  for (const auto point : {QPoint(88, 38), QPoint(90, 40), QPoint(93, 42)}) {
    const auto* healed = layer.pixels().pixel(point.x(), point.y());
    CHECK(std::abs(static_cast<int>(healed[0]) - 20) <= 3);
    CHECK(std::abs(static_cast<int>(healed[1]) - 40) <= 3);
    CHECK(std::abs(static_cast<int>(healed[2]) - 90) <= 3);
    CHECK(healed[3] == 255);
  }
}

// A perfectly closed outline (release exactly on the press point) must commit
// the selection, not read as a click-to-deselect: the click test measures the
// whole traced path's extent, not press-vs-release distance. Covers the Patch
// outline and the plain Lasso, which share the gesture.
void ui_patch_and_lasso_closed_loop_outline_still_selects() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  document.add_pixel_layer("Loop", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();

  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  const auto draw_closed_loop = [&](QPoint top_left, QPoint bottom_right) {
    send_mouse(canvas, QEvent::MouseButtonPress, to_widget(top_left), Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(bottom_right.x(), top_left.y())), Qt::NoButton,
               Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, to_widget(bottom_right), Qt::NoButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(top_left.x(), bottom_right.y())), Qt::NoButton,
               Qt::LeftButton);
    // Close the loop exactly on the press point before releasing there.
    send_mouse(canvas, QEvent::MouseMove, to_widget(top_left), Qt::NoButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(top_left), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };

  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  draw_closed_loop(QPoint(6, 6), QPoint(15, 15));
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));

  canvas.set_tool(patchy::ui::CanvasTool::Lasso);
  draw_closed_loop(QPoint(30, 6), QPoint(44, 16));
  CHECK(canvas.selected_document_region().contains(QPoint(37, 11)));

  // A plain click must still deselect (Replace mode), path-extent test or not.
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(50, 10)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(50, 10)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!canvas.selected_document_rect().has_value());
}

// Renders before/after artifacts of both heals on a textured gradient - the
// fixture class where the pre-membrane math showed starburst streaks and tone
// rings. Inspect ui_spot_healing_gallery_* / ui_patch_tool_gallery_* when
// touching the healing algorithms.
void ui_spot_healing_and_patch_texture_gallery() {
  constexpr std::int32_t width = 256;
  constexpr std::int32_t height = 160;
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      // Smooth diagonal skin-tone gradient plus a fine deterministic weave.
      const auto ramp = static_cast<double>(x) / width * 60.0 + static_cast<double>(y) / height * 40.0;
      const auto weave = 6.0 * std::sin(x * 0.7) * std::sin(y * 0.55);
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(std::clamp(185.0 + ramp * 0.5 + weave, 0.0, 255.0));
      px[1] = static_cast<std::uint8_t>(std::clamp(135.0 + ramp * 0.4 + weave, 0.0, 255.0));
      px[2] = static_cast<std::uint8_t>(std::clamp(110.0 + ramp * 0.3 + weave, 0.0, 255.0));
    }
  }
  // Two dark blemishes: one for the spot heal, one inside the patch region.
  const auto stamp_blemish = [&pixels](QPoint center, int radius) {
    for (std::int32_t y = center.y() - radius; y <= center.y() + radius; ++y) {
      for (std::int32_t x = center.x() - radius; x <= center.x() + radius; ++x) {
        const auto dx = x - center.x();
        const auto dy = y - center.y();
        if (dx * dx + dy * dy > radius * radius || x < 0 || y < 0 || x >= width || y >= height) {
          continue;
        }
        auto* px = pixels.pixel(x, y);
        px[0] = static_cast<std::uint8_t>(px[0] * 2 / 5 + 20);
        px[1] = static_cast<std::uint8_t>(px[1] * 2 / 5 + 10);
        px[2] = static_cast<std::uint8_t>(px[2] * 2 / 5 + 10);
      }
    }
  };
  stamp_blemish(QPoint(64, 60), 11);
  stamp_blemish(QPoint(64, 116), 9);
  // A third one for Remove Object (a marquee around it).
  stamp_blemish(QPoint(220, 120), 10);
  document.add_pixel_layer("Texture", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(width + 72, height + 72);
  canvas.set_document(&document);
  canvas.show();
  canvas.set_zoom(1.0);
  QApplication::processEvents();
  save_widget_artifact("ui_healing_gallery_before", canvas);

  canvas.set_tool(patchy::ui::CanvasTool::SpotHealing);
  canvas.set_brush_size(30);
  canvas.set_brush_softness(35);
  const auto spot = canvas.widget_position_for_document_point(QPoint(64, 60));
  send_mouse(canvas, QEvent::MouseButtonPress, spot, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, spot, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  save_widget_artifact("ui_spot_healing_gallery_after", canvas);

  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  draw_patch_outline(canvas, QPoint(48, 100), QPoint(82, 132));
  drag_patch_region(canvas, QPoint(64, 116), QPoint(180, 116));
  QApplication::processEvents();
  save_widget_artifact("ui_patch_tool_gallery_after", canvas);

  // Destination mode over the same textured gradient: copy a clean piece onto
  // a brighter area, then chain a second drop from the moved selection.
  canvas.set_patch_tool_mode(patchy::ui::CanvasWidget::PatchToolMode::Destination);
  draw_patch_outline(canvas, QPoint(150, 30), QPoint(184, 62));
  drag_patch_region(canvas, QPoint(166, 46), QPoint(96, 100));
  drag_patch_region(canvas, QPoint(96, 100), QPoint(200, 110));
  QApplication::processEvents();
  save_widget_artifact("ui_patch_destination_gallery_after", canvas);

  // Transparent over the same texture: near-invisible by design (same-texture
  // detail transfer), and above all with NO printed selection outline.
  canvas.set_patch_tool_mode(patchy::ui::CanvasWidget::PatchToolMode::Source);
  canvas.set_patch_tool_transparent(true);
  draw_patch_outline(canvas, QPoint(110, 40), QPoint(150, 80));
  drag_patch_region(canvas, QPoint(130, 60), QPoint(40, 60));
  QApplication::processEvents();
  save_widget_artifact("ui_patch_transparent_gallery_after", canvas);
  canvas.set_patch_tool_transparent(false);

  // Remove Object on a marquee around the third blemish: the content-aware
  // exemplar fill first, then the nearest-edge mirror on the same selection.
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  select_document_rect(canvas, QRect(206, 106, 29, 29));
  const auto content_aware = canvas.remove_object_in_selection();
  CHECK(content_aware.applied);
  CHECK(content_aware.method == RemoveObjectMethod::ContentAware);
  save_widget_artifact("ui_remove_object_gallery_content_aware", canvas);
  CHECK(canvas.remove_object_in_selection(RemoveObjectMethod::NearestEdge).applied);
  save_widget_artifact("ui_remove_object_gallery_nearest_edge", canvas);
  canvas.clear_selection();
}

// The canvas as drawn, read at a document pixel (zoom 4: inside its 4 px cell).
QColor canvas_color_at(const QImage& frame, const patchy::ui::CanvasWidget& canvas, QPoint document_point) {
  const auto position = canvas.widget_position_for_document_point(document_point) + QPoint(1, 1);
  return frame.pixelColor(position);
}

// Patch Source shows only the moving outline while dragging (US 10332291 claim 1,
// docs/legal-constraints-filters.md): the original spot keeps its own pixels on screen until
// release, and nothing is drawn at the dragged-to area either.
void ui_patch_tool_source_drag_preview_leaves_original_spot() {
  patchy::Document document(64, 24, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
  for (std::int32_t y = 8; y <= 11; ++y) {
    for (std::int32_t x = 8; x <= 11; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 220;
      px[1] = 220;
      px[2] = 220;
    }
  }
  document.add_pixel_layer("Patch", std::move(pixels));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(256, 96);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();
  draw_patch_outline(canvas, QPoint(5, 5), QPoint(14, 15));
  const auto before = render_widget_image(canvas);

  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(10, 10)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(26, 10)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(42, 10)), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  const auto during = render_widget_image(canvas);
  for (const auto point : {QPoint(8, 8), QPoint(9, 9), QPoint(11, 11)}) {
    CHECK(canvas_color_at(during, canvas, point) == canvas_color_at(before, canvas, point));
  }
  CHECK(canvas_color_at(during, canvas, QPoint(41, 9)) == canvas_color_at(before, canvas, QPoint(41, 9)));
  save_image_artifact("ui_patch_tool_source_drag_outline_only", during);
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(42, 10)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

// A 64 x 24 base with a 4 x 4 bright object at 8..11, outlined with the tool.
struct ContentAwareMoveScene {
  patchy::Document document{64, 24, patchy::PixelFormat::rgba8()};
  patchy::Layer* layer{nullptr};
  patchy::ui::CanvasWidget canvas;

  ContentAwareMoveScene() {
    auto pixels = solid_pixels(64, 24, patchy::PixelFormat::rgba8(), QColor(40, 80, 120, 255));
    for (std::int32_t y = 8; y <= 11; ++y) {
      for (std::int32_t x = 8; x <= 11; ++x) {
        auto* px = pixels.pixel(x, y);
        px[0] = 220;
        px[1] = 220;
        px[2] = 220;
      }
    }
    layer = &document.add_pixel_layer("Object", std::move(pixels));
    canvas.resize(256, 96);
    canvas.set_document(&document);
    canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
    canvas.show();
    canvas.set_zoom(4.0);
    QApplication::processEvents();
    draw_patch_outline(canvas, QPoint(5, 5), QPoint(14, 15));
  }

  [[nodiscard]] std::array<int, 4> pixel(int x, int y) const {
    const auto* px = std::as_const(*layer).pixels().pixel(x, y);
    return {px[0], px[1], px[2], px[3]};
  }
};

constexpr std::array<int, 4> kContentAwareMoveBase{40, 80, 120, 255};
constexpr std::array<int, 4> kContentAwareMoveObject{220, 220, 220, 255};

// Move: the ghost follows the pointer while the original spot stays exactly as it was
// on screen and in the layer; on release the old spot is filled from its surroundings
// and the object lands healed at the drop point, with the selection following it.
void ui_content_aware_move_move_fills_old_spot_and_places_copy() {
  ContentAwareMoveScene scene;
  auto& canvas = scene.canvas;
  CHECK(canvas.content_aware_move_mode() == patchy::ui::CanvasWidget::ContentAwareMoveMode::Move);
  CHECK(canvas.selected_document_region().contains(QPoint(10, 10)));
  const auto before = render_widget_image(canvas);
  const auto to_widget = [&canvas](QPoint point) {
    return canvas.widget_position_for_document_point(point);
  };
  send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(10, 10)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(26, 10)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(42, 10)), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  const auto during = render_widget_image(canvas);
  // Nothing is written or shown in the old spot mid-drag (US 9575641 / US 10332291).
  CHECK((scene.pixel(9, 9) == kContentAwareMoveObject));
  for (const auto point : {QPoint(8, 8), QPoint(9, 9), QPoint(11, 11)}) {
    CHECK(canvas_color_at(during, canvas, point) == canvas_color_at(before, canvas, point));
  }
  // The raw ghost is at the drop point.
  CHECK(canvas_color_at(during, canvas, QPoint(41, 9)) != canvas_color_at(before, canvas, QPoint(41, 9)));
  CHECK(canvas_color_at(during, canvas, QPoint(41, 9)) == canvas_color_at(before, canvas, QPoint(9, 9)));
  send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(42, 10)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // Uniform surroundings on both sides: the fill and the copy are exact.
  for (const auto point : {QPoint(8, 8), QPoint(10, 10), QPoint(11, 11)}) {
    CHECK((scene.pixel(point.x(), point.y()) == kContentAwareMoveBase));
  }
  for (const auto point : {QPoint(40, 8), QPoint(42, 10), QPoint(43, 11)}) {
    CHECK((scene.pixel(point.x(), point.y()) == kContentAwareMoveObject));
  }
  CHECK((scene.pixel(46, 10) == kContentAwareMoveBase));
  CHECK(canvas.selected_document_region().contains(QPoint(42, 10)));
  CHECK(!canvas.selected_document_region().contains(QPoint(10, 10)));
}

// Extend copies the object and leaves the original where it was.
void ui_content_aware_move_extend_keeps_original() {
  ContentAwareMoveScene scene;
  scene.canvas.set_content_aware_move_mode(patchy::ui::CanvasWidget::ContentAwareMoveMode::Extend);
  drag_patch_region(scene.canvas, QPoint(10, 10), QPoint(42, 10));
  for (const auto point : {QPoint(8, 8), QPoint(11, 11), QPoint(40, 8), QPoint(43, 11)}) {
    CHECK((scene.pixel(point.x(), point.y()) == kContentAwareMoveObject));
  }
  CHECK((scene.pixel(6, 6) == kContentAwareMoveBase));
  CHECK(scene.canvas.selected_document_region().contains(QPoint(42, 10)));
}

// The old spot's shape-derived fill skips the drop region: the nearest-edge mirror
// above the object would read the red band the object is dropped into, so the fill
// takes the next clean candidate (the plain area below) and stays the base color.
void ui_content_aware_move_fill_skips_the_drop_region() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(48, 48, patchy::PixelFormat::rgba8(), QColor(90, 90, 90, 255));
  for (std::int32_t y = 0; y <= 14; ++y) {
    for (std::int32_t x = 12; x <= 33; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 200;
      px[1] = 30;
      px[2] = 30;
    }
  }
  for (std::int32_t y = 20; y <= 25; ++y) {
    for (std::int32_t x = 20; x <= 25; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 250;
      px[1] = 250;
      px[2] = 250;
    }
  }
  auto& layer = document.add_pixel_layer("Object", std::move(pixels));
  patchy::ui::CanvasWidget canvas;
  canvas.resize(220, 220);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
  canvas.show();
  canvas.set_zoom(4.0);
  QApplication::processEvents();
  draw_patch_outline(canvas, QPoint(17, 17), QPoint(28, 28));
  drag_patch_region(canvas, QPoint(22, 22), QPoint(22, 8));
  for (const auto point : {QPoint(20, 20), QPoint(22, 22), QPoint(25, 25)}) {
    const auto* px = std::as_const(layer).pixels().pixel(point.x(), point.y());
    CHECK(px[0] == 90 && px[1] == 90 && px[2] == 90);
  }
}

// In the window: the tool sits after Patch in the Healing flyout with no shortcut of
// its own, shows its Mode on the options bar, Escape cancels a drag with no history,
// and the move is one pixel step plus the selection step, both undoable.
void ui_content_aware_move_tool_in_flyout_escape_and_undo() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* healing_button = window.findChild<QToolButton*>(QStringLiteral("healingToolButton"));
  auto* action = require_action(window, "toolContentAwareMoveAction");
  CHECK(healing_button != nullptr && healing_button->menu() != nullptr);
  if (healing_button == nullptr || healing_button->menu() == nullptr) {
    return;
  }
  const auto menu_actions = healing_button->menu()->actions();
  CHECK(menu_actions.indexOf(action) == menu_actions.indexOf(require_action(window, "toolPatchAction")) + 1);
  CHECK(action->shortcut().isEmpty());
  CHECK(action->property(patchy::ui::kToolPaletteToolIdProperty).toString() ==
        QStringLiteral("tools.content_aware_move"));
  action->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::ContentAwareMove);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("contentAwareMoveModeCombo"));
  auto* sample_combo = window.findChild<QComboBox*>(QStringLiteral("retouchSampleLayersCombo"));
  CHECK(mode_combo != nullptr && mode_combo->isVisible() && mode_combo->count() == 2);
  CHECK(sample_combo != nullptr && sample_combo->isVisible());
  CHECK(window.findChild<QWidget*>(QStringLiteral("patchModeCombo"))->isVisible() == false);
  if (mode_combo == nullptr) {
    return;
  }
  mode_combo->setCurrentIndex(1);
  CHECK(canvas->content_aware_move_mode() == patchy::ui::CanvasWidget::ContentAwareMoveMode::Extend);
  mode_combo->setCurrentIndex(0);
  CHECK(canvas->content_aware_move_mode() == patchy::ui::CanvasWidget::ContentAwareMoveMode::Move);
  if (auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options")); options_bar != nullptr) {
    save_widget_artifact("ui_content_aware_move_options_bar", *options_bar);
  }

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto active = document.active_layer_id();
  auto* active_layer = active.has_value() ? document.find_layer(*active) : nullptr;
  CHECK(active_layer != nullptr && active_layer->pixels().width() > 90 && active_layer->pixels().height() > 40);
  if (active_layer == nullptr || active_layer->pixels().width() <= 90 || active_layer->pixels().height() <= 40) {
    return;
  }
  {
    auto& pixels = active_layer->pixels();
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      for (std::int32_t x = 0; x < pixels.width(); ++x) {
        auto* px = pixels.pixel(x, y);
        const bool object = x >= 20 && x <= 29 && y >= 20 && y <= 29;
        px[0] = object ? 220 : 40;
        px[1] = object ? 220 : 80;
        px[2] = object ? 220 : 120;
        if (pixels.format().channels >= 4) {
          px[3] = 255;
        }
      }
    }
  }
  const auto layer_id = active_layer->id();
  canvas->document_changed();
  QApplication::processEvents();
  const auto pixel = [&](int x, int y) {
    const auto* px = std::as_const(*document.find_layer(layer_id)).pixels().pixel(x, y);
    return std::array<int, 3>{px[0], px[1], px[2]};
  };
  canvas->set_zoom(2.0);
  QApplication::processEvents();
  draw_patch_outline(*canvas, QPoint(16, 16), QPoint(34, 34));
  CHECK(canvas->selected_document_region().contains(QPoint(25, 25)));
  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto to_widget = [canvas](QPoint point) { return canvas->widget_position_for_document_point(point); };

  send_mouse(*canvas, QEvent::MouseButtonPress, to_widget(QPoint(25, 25)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, to_widget(QPoint(70, 25)), Qt::NoButton, Qt::LeftButton);
  send_key(*canvas, Qt::Key_Escape);
  send_mouse(*canvas, QEvent::MouseButtonRelease, to_widget(QPoint(70, 25)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK((pixel(25, 25) == std::array<int, 3>{220, 220, 220}));
  CHECK((pixel(70, 25) == std::array<int, 3>{40, 80, 120}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(canvas->selected_document_region().contains(QPoint(25, 25)));

  drag_patch_region(*canvas, QPoint(25, 25), QPoint(70, 25));
  CHECK((pixel(25, 25) == std::array<int, 3>{40, 80, 120}));
  CHECK((pixel(70, 25) == std::array<int, 3>{220, 220, 220}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(canvas->selected_document_region().contains(QPoint(25, 25)));
  CHECK((pixel(70, 25) == std::array<int, 3>{220, 220, 220}));
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK((pixel(25, 25) == std::array<int, 3>{220, 220, 220}));
  CHECK((pixel(70, 25) == std::array<int, 3>{40, 80, 120}));
}

// Feather (GitHub issue 599 follow-up): the tool's own outline takes its Feather, and the
// soft coverage softens the copy's edge where it lands. A striped object (columns of 230 and
// 130) on a plain base, copied with Extend: with no feather the base two pixels outside the
// drop's outline stays exact and the stripes run at full strength up to the outline; with
// a 4 px feather the edge spreads outside and the stripes fade at the outline.
void ui_content_aware_move_feather_softens_drop_edge() {
  constexpr std::array<int, 3> kBase{40, 80, 120};
  const auto run = [&](int feather, bool& soft_outline) {
    patchy::Document document(96, 32, patchy::PixelFormat::rgba8());
    auto pixels = solid_pixels(96, 32, patchy::PixelFormat::rgba8(), QColor(kBase[0], kBase[1], kBase[2], 255));
    for (std::int32_t y = 4; y <= 27; ++y) {
      for (std::int32_t x = 4; x <= 35; ++x) {
        auto* px = pixels.pixel(x, y);
        const auto value = static_cast<std::uint8_t>(x % 2 == 0 ? 230 : 130);
        px[0] = value;
        px[1] = value;
        px[2] = value;
      }
    }
    auto& layer = document.add_pixel_layer("Stripes", std::move(pixels));
    patchy::ui::CanvasWidget canvas;
    canvas.resize(400, 140);
    canvas.set_document(&document);
    canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
    canvas.set_content_aware_move_mode(patchy::ui::CanvasWidget::ContentAwareMoveMode::Extend);
    canvas.set_selection_feather_radius(feather);
    canvas.set_selection_antialias(true);
    canvas.show();
    canvas.set_zoom(4.0);
    QApplication::processEvents();
    draw_patch_outline(canvas, QPoint(10, 10), QPoint(26, 22));
    soft_outline = canvas.selection_alpha_at(QPoint(8, 16)) > 0U && canvas.selection_alpha_at(QPoint(8, 16)) < 255U;
    // A wide feather lowers even the middle of this small outline a little.
    CHECK(canvas.selection_alpha_at(QPoint(18, 16)) > 200U);
    drag_patch_region(canvas, QPoint(18, 16), QPoint(66, 16));
    return std::as_const(layer).pixels();
  };
  bool hard_soft_outline = true;
  bool feathered_soft_outline = false;
  const auto hard = run(0, hard_soft_outline);
  const auto feathered = run(4, feathered_soft_outline);
  CHECK(!hard_soft_outline);
  CHECK(feathered_soft_outline);
  // The drop's outline is at x = 58 (10 + 48).
  const auto off_base = [&](const patchy::PixelBuffer& pixels, int x) {
    const auto* px = pixels.pixel(x, 16);
    return std::abs(px[0] - kBase[0]) + std::abs(px[1] - kBase[1]) + std::abs(px[2] - kBase[2]);
  };
  const auto stripe_strength = [&](const patchy::PixelBuffer& pixels, int x) {
    return std::abs(static_cast<int>(pixels.pixel(x, 16)[0]) - static_cast<int>(pixels.pixel(x + 1, 16)[0]));
  };
  int hard_outside = 0;
  int feathered_outside = 0;
  for (int x = 55; x <= 56; ++x) {
    hard_outside += off_base(hard, x);
    feathered_outside += off_base(feathered, x);
  }
  CHECK(hard_outside == 0);
  CHECK(feathered_outside > 0);
  const auto hard_edge = stripe_strength(hard, 58) + stripe_strength(hard, 59);
  const auto feathered_edge = stripe_strength(feathered, 58) + stripe_strength(feathered, 59);
  CHECK(feathered_edge < hard_edge);
  // Well inside, both carry the stripes.
  CHECK(stripe_strength(feathered, 66) > 40);
}

// Content-Aware Move's Feather, Anti-alias and Destination (GitHub issue 599 follow-up):
// shown for the tool, its own Feather/Anti-alias slot and keys, Destination stored as a
// token and read by the next window; New Layer leaves the active layer untouched, puts
// the filled spot and the moved object on one new layer above it, selects that layer, and
// one Undo of the pixel step takes the layer away again.
void ui_content_aware_move_options_persist_and_new_layer_destination() {
  SettingsValueRestorer feather_restorer(QStringLiteral("tools/contentAwareMoveFeather"));
  SettingsValueRestorer anti_alias_restorer(QStringLiteral("tools/contentAwareMoveAntiAlias"));
  SettingsValueRestorer destination_restorer(QStringLiteral("tools/contentAwareMoveDestination"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("tools/contentAwareMoveFeather"));
    settings.remove(QStringLiteral("tools/contentAwareMoveAntiAlias"));
    settings.remove(QStringLiteral("tools/contentAwareMoveDestination"));
  }
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* canvas = require_canvas(window);
    require_action(window, "toolContentAwareMoveAction")->trigger();
    QApplication::processEvents();
    auto* feather = window.findChild<QSpinBox*>(QStringLiteral("selectionFeatherSpin"));
    auto* anti_alias = window.findChild<QCheckBox*>(QStringLiteral("selectionAntiAliasCheck"));
    auto* destination = window.findChild<QComboBox*>(QStringLiteral("contentAwareMoveDestinationCombo"));
    CHECK(feather != nullptr && feather->isVisible());
    CHECK(anti_alias != nullptr && anti_alias->isVisible());
    CHECK(destination != nullptr && destination->isVisible() && destination->count() == 2);
    if (feather == nullptr || anti_alias == nullptr || destination == nullptr) {
      return;
    }
    CHECK(feather->value() == 0);
    CHECK(anti_alias->isChecked());
    CHECK(destination->itemText(0) == QStringLiteral("Current Layer"));
    CHECK(destination->itemText(1) == QStringLiteral("New Layer"));
    CHECK(canvas->content_aware_move_destination() ==
          patchy::ui::CanvasWidget::ContentAwareMoveDestination::CurrentLayer);
    if (auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options")); options_bar != nullptr) {
      save_widget_artifact("ui_content_aware_move_options_bar_feather_destination", *options_bar);
    }
    feather->setValue(3);
    anti_alias->setChecked(false);
    destination->setCurrentIndex(1);
    QApplication::processEvents();
    CHECK(canvas->selection_feather_radius() == 3);
    CHECK(!canvas->selection_antialias());
    CHECK(canvas->content_aware_move_destination() == patchy::ui::CanvasWidget::ContentAwareMoveDestination::NewLayer);
    // The Lasso keeps its own slot; coming back restores the tool's values.
    require_action(window, "toolLassoAction")->trigger();
    QApplication::processEvents();
    require_action(window, "toolContentAwareMoveAction")->trigger();
    QApplication::processEvents();
    CHECK(feather->value() == 3);
    CHECK(!anti_alias->isChecked());
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/contentAwareMoveFeather")).toInt() == 3);
    CHECK(!settings.value(QStringLiteral("tools/contentAwareMoveAntiAlias")).toBool());
    CHECK(settings.value(QStringLiteral("tools/contentAwareMoveDestination")).toString() == QStringLiteral("newLayer"));
  }

  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  CHECK(canvas->content_aware_move_destination() == patchy::ui::CanvasWidget::ContentAwareMoveDestination::NewLayer);
  require_action(window, "toolContentAwareMoveAction")->trigger();
  QApplication::processEvents();
  auto* feather = window.findChild<QSpinBox*>(QStringLiteral("selectionFeatherSpin"));
  auto* anti_alias = window.findChild<QCheckBox*>(QStringLiteral("selectionAntiAliasCheck"));
  auto* destination = window.findChild<QComboBox*>(QStringLiteral("contentAwareMoveDestinationCombo"));
  CHECK(feather != nullptr && feather->value() == 3);
  CHECK(anti_alias != nullptr && !anti_alias->isChecked());
  CHECK(destination != nullptr && destination->currentIndex() == 1);
  if (feather == nullptr || anti_alias == nullptr) {
    return;
  }
  // Hard edges for exact pixels below.
  feather->setValue(0);
  anti_alias->setChecked(true);
  QApplication::processEvents();

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto active = document.active_layer_id();
  auto* active_layer = active.has_value() ? document.find_layer(*active) : nullptr;
  CHECK(active_layer != nullptr && active_layer->pixels().width() > 90 && active_layer->pixels().height() > 40);
  if (active_layer == nullptr || active_layer->pixels().width() <= 90 || active_layer->pixels().height() <= 40) {
    return;
  }
  {
    auto& pixels = active_layer->pixels();
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      for (std::int32_t x = 0; x < pixels.width(); ++x) {
        auto* px = pixels.pixel(x, y);
        const bool object = x >= 20 && x <= 29 && y >= 20 && y <= 29;
        px[0] = object ? 220 : 40;
        px[1] = object ? 220 : 80;
        px[2] = object ? 220 : 120;
        if (pixels.format().channels >= 4) {
          px[3] = 255;
        }
      }
    }
  }
  const auto source_id = active_layer->id();
  const auto source_bytes = std::vector<std::uint8_t>(std::as_const(*active_layer).pixels().data().begin(),
                                                      std::as_const(*active_layer).pixels().data().end());
  const auto layer_count = document.layers().size();
  canvas->document_changed();
  QApplication::processEvents();
  canvas->set_zoom(2.0);
  QApplication::processEvents();
  draw_patch_outline(*canvas, QPoint(16, 16), QPoint(34, 34));
  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  drag_patch_region(*canvas, QPoint(25, 25), QPoint(70, 25));

  const auto source_unchanged = [&] {
    const auto* source = std::as_const(document).find_layer(source_id);
    if (source == nullptr) {
      return false;
    }
    const auto bytes = source->pixels().data();
    return std::equal(bytes.begin(), bytes.end(), source_bytes.begin(), source_bytes.end());
  };
  CHECK(source_unchanged());
  CHECK(document.layers().size() == layer_count + 1U);
  const auto new_id = std::as_const(document).active_layer_id();
  CHECK(new_id.has_value() && *new_id != source_id);
  const auto* result = new_id.has_value() ? std::as_const(document).find_layer(*new_id) : nullptr;
  CHECK(result != nullptr);
  if (result == nullptr) {
    return;
  }
  CHECK(result->name() == "Content-Aware Move");
  CHECK(document.layers().back().id() == *new_id);
  const auto result_pixel = [&](int x, int y) {
    const auto bounds = result->bounds();
    if (x < bounds.x || y < bounds.y || x >= bounds.x + bounds.width || y >= bounds.y + bounds.height) {
      return std::array<int, 4>{0, 0, 0, 0};
    }
    const auto* px = result->pixels().pixel(x - bounds.x, y - bounds.y);
    return std::array<int, 4>{px[0], px[1], px[2], px[3]};
  };
  // The filled old spot and the moved object, nothing else.
  CHECK((result_pixel(25, 25) == std::array<int, 4>{40, 80, 120, 255}));
  CHECK((result_pixel(70, 25) == std::array<int, 4>{220, 220, 220, 255}));
  CHECK(result_pixel(5, 5)[3] == 0);
  CHECK(result_pixel(50, 25)[3] == 0);
  CHECK(canvas->selected_document_region().contains(QPoint(70, 25)));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(document.layers().size() == layer_count);
  CHECK(source_unchanged());
  destination->setCurrentIndex(0);
  QApplication::processEvents();
}

// Shots for review: a pebble on a textured ground moved with Move (before, the
// mid-drag ghost, after) and copied with Extend.
void ui_content_aware_move_gallery() {
  static constexpr std::int32_t width = 256;
  static constexpr std::int32_t height = 160;
  const auto make_document = [] {
    auto document = std::make_unique<patchy::Document>(width, height, patchy::PixelFormat::rgba8());
    auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
    for (std::int32_t y = 0; y < height; ++y) {
      for (std::int32_t x = 0; x < width; ++x) {
        // A sandy ground: a soft diagonal light falloff plus a fine deterministic grain.
        const auto ramp = static_cast<double>(x) / width * 30.0 + static_cast<double>(y) / height * 45.0;
        const auto grain = 7.0 * std::sin(x * 1.3 + y * 0.4) * std::sin(y * 0.9 - x * 0.2);
        auto* px = pixels.pixel(x, y);
        px[0] = static_cast<std::uint8_t>(std::clamp(205.0 - ramp + grain, 0.0, 255.0));
        px[1] = static_cast<std::uint8_t>(std::clamp(180.0 - ramp + grain, 0.0, 255.0));
        px[2] = static_cast<std::uint8_t>(std::clamp(140.0 - ramp * 0.8 + grain, 0.0, 255.0));
      }
    }
    // A shaded pebble with a highlight.
    const QPoint center(70, 70);
    for (std::int32_t y = center.y() - 18; y <= center.y() + 18; ++y) {
      for (std::int32_t x = center.x() - 24; x <= center.x() + 24; ++x) {
        const auto dx = static_cast<double>(x - center.x()) / 22.0;
        const auto dy = static_cast<double>(y - center.y()) / 16.0;
        const auto r2 = dx * dx + dy * dy;
        if (r2 > 1.0) {
          continue;
        }
        const auto light = std::clamp(1.0 - 0.9 * ((dx + 0.35) * (dx + 0.35) + (dy + 0.4) * (dy + 0.4)), 0.0, 1.0);
        auto* px = pixels.pixel(x, y);
        px[0] = static_cast<std::uint8_t>(std::clamp(60.0 + 120.0 * light, 0.0, 255.0));
        px[1] = static_cast<std::uint8_t>(std::clamp(70.0 + 110.0 * light, 0.0, 255.0));
        px[2] = static_cast<std::uint8_t>(std::clamp(85.0 + 100.0 * light, 0.0, 255.0));
      }
    }
    document->add_pixel_layer("Ground", std::move(pixels));
    return document;
  };
  const auto run = [&](patchy::ui::CanvasWidget::ContentAwareMoveMode mode, const char* before_name,
                       const char* during_name, const char* after_name) {
    auto document = make_document();
    patchy::ui::CanvasWidget canvas;
    canvas.resize(width + 72, height + 72);
    canvas.set_document(document.get());
    canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
    canvas.set_content_aware_move_mode(mode);
    canvas.show();
    canvas.set_zoom(1.0);
    QApplication::processEvents();
    draw_patch_outline(canvas, QPoint(42, 50), QPoint(98, 90));
    if (before_name != nullptr) {
      save_widget_artifact(before_name, canvas);
    }
    const auto to_widget = [&canvas](QPoint point) {
      return canvas.widget_position_for_document_point(point);
    };
    send_mouse(canvas, QEvent::MouseButtonPress, to_widget(QPoint(70, 70)), Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(130, 90)), Qt::NoButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, to_widget(QPoint(180, 100)), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    if (during_name != nullptr) {
      save_widget_artifact(during_name, canvas);
    }
    send_mouse(canvas, QEvent::MouseButtonRelease, to_widget(QPoint(180, 100)), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    canvas.clear_selection();
    QApplication::processEvents();
    save_widget_artifact(after_name, canvas);
    // The old spot no longer holds the dark pebble (Move) or still does (Extend).
    const auto* old_spot = std::as_const(*document).layers().back().pixels().pixel(70, 74);
    CHECK((old_spot[0] > 150) == (mode == patchy::ui::CanvasWidget::ContentAwareMoveMode::Move));
    const auto* new_spot = std::as_const(*document).layers().back().pixels().pixel(180, 104);
    CHECK(new_spot[0] < 150);
  };
  run(patchy::ui::CanvasWidget::ContentAwareMoveMode::Move, "ui_content_aware_move_before",
      "ui_content_aware_move_during", "ui_content_aware_move_after");
  run(patchy::ui::CanvasWidget::ContentAwareMoveMode::Extend, nullptr, nullptr, "ui_content_aware_move_extend");
}

// Real photos for Content-Aware Move (local-test-fixtures/content-aware-move, README.md
// there lists each source and licence): a loose rectangle around an ordinary object and
// a drop offset onto the surroundings.
struct ContentAwareMovePhotoCase {
  const char* name;
  QRect object;
  QPoint delta;
};

constexpr std::array<ContentAwareMovePhotoCase, 9> kContentAwareMovePhotoCases{{
    {"chair-pear-room", QRect(QPoint(232, 108), QPoint(457, 534)), QPoint(250, 0)},
    {"chairs-room", QRect(QPoint(664, 186), QPoint(779, 296)), QPoint(-520, -20)},
    {"lawn-chair-cat", QRect(QPoint(208, 58), QPoint(508, 390)), QPoint(-195, 100)},
    {"wall-lamp", QRect(QPoint(218, 294), QPoint(394, 496)), QPoint(0, 250)},
    {"wall-sconce", QRect(QPoint(230, 28), QPoint(364, 248)), QPoint(0, 215)},
    {"ceiling-lamp", QRect(QPoint(172, 28), QPoint(568, 392)), QPoint(220, 0)},
    {"living-room", QRect(QPoint(574, 18), QPoint(658, 278)), QPoint(-370, 0)},
    {"beach-person", QRect(QPoint(280, 282), QPoint(352, 432)), QPoint(260, 30)},
    {"lawn-bowls", QRect(QPoint(312, 340), QPoint(460, 488)), QPoint(250, 60)},
}};

std::filesystem::path content_aware_move_photo_path(const char* name) {
  return patchy::test::local_fixtures_root() / "content-aware-move" /
         (std::string(name) + ".jpg");
}

// One run on a fresh copy of the photo: `run` drives the canvas, the result is saved as
// cam_<photo>_<label>.png.
void run_content_aware_move_photo(const ContentAwareMovePhotoCase& photo, const char* label,
                                  const std::function<void(patchy::ui::CanvasWidget&)>& run) {
  QImage image(patchy::ui::to_qstring(content_aware_move_photo_path(photo.name)));
  CHECK(!image.isNull());
  if (image.isNull()) {
    return;
  }
  auto document = patchy::ui::document_from_qimage(image.convertToFormat(QImage::Format_RGBA8888), "Photo");
  patchy::ui::CanvasWidget canvas;
  canvas.resize(document.width() + 80, document.height() + 80);
  canvas.set_document(&document);
  canvas.show();
  canvas.set_zoom(1.0);
  QApplication::processEvents();
  run(canvas);
  QApplication::processEvents();
  save_image_artifact(std::string("cam_") + photo.name + "_" + label,
                      patchy::ui::qimage_from_document(document, false));
}

// Comparison sheets on real photos: Content-Aware Move (Move, Extend), the Patch tool
// (Destination; Source over the old spot, sampling the drop area) and Remove Object on
// the old spot, all from the same loose rectangle. Artifacts only; the quality checks
// are in ui_content_aware_move_photo_fill_has_no_object_pixels.
void ui_content_aware_move_real_photo_sheets() {
  if (!std::filesystem::exists(content_aware_move_photo_path("wall-lamp"))) {
    patchy::test::skip("no local-test-fixtures/content-aware-move photos");
  }
  for (const auto& photo : kContentAwareMovePhotoCases) {
    const auto center = photo.object.center();
    const auto select = [&photo](patchy::ui::CanvasWidget& canvas) { select_document_rect(canvas, photo.object); };
    run_content_aware_move_photo(photo, "original", [](patchy::ui::CanvasWidget&) {});
    run_content_aware_move_photo(photo, "move", [&](patchy::ui::CanvasWidget& canvas) {
      canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
      select(canvas);
      drag_patch_region(canvas, center, center + photo.delta);
    });
    run_content_aware_move_photo(photo, "extend", [&](patchy::ui::CanvasWidget& canvas) {
      canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
      canvas.set_content_aware_move_mode(patchy::ui::CanvasWidget::ContentAwareMoveMode::Extend);
      select(canvas);
      drag_patch_region(canvas, center, center + photo.delta);
    });
    run_content_aware_move_photo(photo, "patch_destination", [&](patchy::ui::CanvasWidget& canvas) {
      canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
      canvas.set_patch_tool_mode(patchy::ui::CanvasWidget::PatchToolMode::Destination);
      select(canvas);
      drag_patch_region(canvas, center, center + photo.delta);
    });
    run_content_aware_move_photo(photo, "patch_source", [&](patchy::ui::CanvasWidget& canvas) {
      canvas.set_tool(patchy::ui::CanvasTool::PatchTool);
      canvas.set_patch_tool_mode(patchy::ui::CanvasWidget::PatchToolMode::Source);
      select(canvas);
      drag_patch_region(canvas, center, center + photo.delta);
    });
    run_content_aware_move_photo(photo, "remove_object", [&](patchy::ui::CanvasWidget& canvas) {
      canvas.set_tool(patchy::ui::CanvasTool::Marquee);
      select(canvas);
      CHECK(canvas.remove_object_in_selection().applied);
    });

  }
}

// Quality on committed real photos (test-fixtures/content-aware-move, CC0 crops; README.md
// there): after a Move the old spot holds no object pixels (dark pixels in the old box drop
// below a fifth of what the object had; logs and shadows on the beach keep a few), the object lands at the drop point, and the
// middle of the moved object keeps its own colours (the edge band, not the whole-region
// tone shift of Patch Destination).
void ui_content_aware_move_photo_fill_has_no_object_pixels() {
  struct Case {
    const char* file;
    QRect object;
    QPoint delta;
    int dark;  // luminance below this counts as object
  };
  const std::array<Case, 2> cases{{
      {"beach-person.jpg", QRect(QPoint(130, 82), QPoint(202, 232)), QPoint(260, 30), 40},
      {"wall-sconce.jpg", QRect(QPoint(110, 28), QPoint(244, 248)), QPoint(0, 215), 100},
  }};
  for (const auto& photo : cases) {
    const auto path =
        patchy::test::source_root_path() / "test-fixtures" / "content-aware-move" / std::string(photo.file);
    QImage image(patchy::ui::to_qstring(path));
    CHECK(!image.isNull());
    if (image.isNull()) {
      continue;
    }
    auto document = patchy::ui::document_from_qimage(image.convertToFormat(QImage::Format_RGBA8888), "Photo");
    const auto before = patchy::ui::qimage_from_document(document, false).convertToFormat(QImage::Format_RGBA8888);
    patchy::ui::CanvasWidget canvas;
    canvas.resize(document.width() + 80, document.height() + 80);
    canvas.set_document(&document);
    canvas.set_tool(patchy::ui::CanvasTool::ContentAwareMove);
    canvas.show();
    canvas.set_zoom(1.0);
    QApplication::processEvents();
    select_document_rect(canvas, photo.object);
    const auto center = photo.object.center();
    drag_patch_region(canvas, center, center + photo.delta);
    const auto after = patchy::ui::qimage_from_document(document, false).convertToFormat(QImage::Format_RGBA8888);
    save_image_artifact(std::string("ui_content_aware_move_photo_") + photo.file, after);

    const auto dark_count = [&photo](const QImage& frame, QRect box) {
      int count = 0;
      for (int y = box.top(); y <= box.bottom(); ++y) {
        for (int x = box.left(); x <= box.right(); ++x) {
          const auto c = frame.pixelColor(x, y);
          count += (c.red() * 77 + c.green() * 150 + c.blue() * 29) / 256 < photo.dark ? 1 : 0;
        }
      }
      return count;
    };
    const auto core = photo.object.adjusted(4, 4, -4, -4);
    const auto object_dark = dark_count(before, core);
    const auto left_dark = dark_count(after, core);
    const auto moved_dark = dark_count(after, core.translated(photo.delta));
    std::printf("[INFO] %s: dark pixels in the old box %d -> %d, at the drop %d\n", photo.file, object_dark, left_dark,
                moved_dark);
    CHECK(object_dark > 500);
    CHECK(left_dark * 5 < object_dark);
    CHECK(moved_dark * 10 > object_dark * 7);

    // The middle of the moved object keeps its colours: mean RGB of the box shrunk past
    // the edge band, before and after the move, within 6 levels per channel.
    const auto band = patchy::ui::CanvasWidget::content_aware_move_edge_band(photo.object);
    const auto middle = photo.object.adjusted(band + 2, band + 2, -band - 2, -band - 2);
    const auto mean = [](const QImage& frame, QRect box) {
      std::array<std::int64_t, 3> sum{};
      for (int y = box.top(); y <= box.bottom(); ++y) {
        for (int x = box.left(); x <= box.right(); ++x) {
          const auto c = frame.pixelColor(x, y);
          sum[0] += c.red();
          sum[1] += c.green();
          sum[2] += c.blue();
        }
      }
      const auto n = std::max<std::int64_t>(1, static_cast<std::int64_t>(box.width()) * box.height());
      return std::array<std::int64_t, 3>{sum[0] / n, sum[1] / n, sum[2] / n};
    };
    const auto original_mean = mean(before, middle);
    const auto moved_mean = mean(after, middle.translated(photo.delta));
    for (std::size_t channel = 0; channel < 3; ++channel) {
      CHECK(std::abs(original_mean[channel] - moved_mean[channel]) <= 6);
    }
  }
}

void ui_patch_options_sync_canvas_and_persist() {
  SettingsValueRestorer mode_restorer(QStringLiteral("tools/patchMode"));
  SettingsValueRestorer transparent_restorer(QStringLiteral("tools/patchTransparent"));
  SettingsValueRestorer sample_restorer(QStringLiteral("tools/retouchSampleAllLayers"));
  SettingsValueRestorer sample_layers_restorer(QStringLiteral("tools/retouchSampleLayers"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("tools/patchMode"));
    settings.remove(QStringLiteral("tools/patchTransparent"));
    settings.remove(QStringLiteral("tools/retouchSampleLayers"));
    settings.remove(QStringLiteral("tools/retouchSampleAllLayers"));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  CHECK(canvas->retouch_sample_layers() == patchy::SampleLayers::AllLayers);
  // Startup defaults are deliberate: Source mode, Transparent off.
  CHECK(canvas->patch_tool_mode() == patchy::ui::CanvasWidget::PatchToolMode::Source);
  CHECK(!canvas->patch_tool_transparent());

  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("patchModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);
  CHECK(canvas->patch_tool_mode() == patchy::ui::CanvasWidget::PatchToolMode::Destination);

  auto* transparent_check = window.findChild<QCheckBox*>(QStringLiteral("patchTransparentCheck"));
  CHECK(transparent_check != nullptr);
  transparent_check->setChecked(true);
  CHECK(canvas->patch_tool_transparent());

  auto* sample_combo = window.findChild<QComboBox*>(QStringLiteral("retouchSampleLayersCombo"));
  CHECK(sample_combo != nullptr);
  sample_combo->setCurrentIndex(0);
  CHECK(canvas->retouch_sample_layers() == patchy::SampleLayers::CurrentLayer);

  // Sample persists; Patch mode and Transparent are session-only, so the retired
  // keys must stay unwritten (every startup begins at Source with Transparent off).
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("tools/retouchSampleLayers")).toString() == QStringLiteral("current"));
  CHECK(!settings.value(QStringLiteral("tools/retouchSampleAllLayers")).toBool());
  CHECK(!settings.contains(QStringLiteral("tools/patchMode")));
  CHECK(!settings.contains(QStringLiteral("tools/patchTransparent")));
}

// Paints the active layer skin-toned with a flash-red pupil (10 x 10 at 20,20) and a second
// red patch at 50,50, outside a click's box; returns the layer id.
std::optional<patchy::LayerId> paint_red_eye_layer(patchy::Document& document) {
  const auto active = document.active_layer_id();
  auto* layer = active.has_value() ? document.find_layer(*active) : nullptr;
  if (layer == nullptr) {
    return std::nullopt;
  }
  auto& pixels = layer->pixels();
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      auto* px = pixels.pixel(x, y);
      const bool pupil = x >= 20 && x < 30 && y >= 20 && y < 30;
      const bool other = x >= 50 && x < 56 && y >= 50 && y < 56;
      px[0] = pupil || other ? 200 : 215;
      px[1] = pupil || other ? 40 : 165;
      px[2] = pupil || other ? 40 : 135;
      if (pixels.format().channels >= 4) {
        px[3] = 255;
      }
    }
  }
  return layer->id();
}

// The Red Eye tool sits in the healing flyout after Patch, shows Pupil Size and Darken
// Amount in the options bar (spin box and slider, saved under tools/redEye*), corrects the
// pupil under a click as one undo step, leaves a red area outside its box alone, and
// corrects inside a drag box (Esc mid-drag writes nothing).
// The Red Eye correction on real flash photos (test-fixtures/red-eye, licenses in its
// README): one click on each pupil at the default settings. Afterwards no pixel of the
// corrected area plus a 2 px ring is still clearly red (red-eye strength: bright, red 1.7x and
// 45 levels above green and blue, hue within 10 degrees of red; reddish skin stays out), nothing outside the area changed, the area did not
// leak far past the pupil, and the glint keeps its brightness.
void ui_red_eye_real_photos_leave_no_red_fringe() {
  struct Photo {
    const char* file;
    std::vector<QPoint> pupils;
  };
  const std::vector<Photo> photos{
      {"bold.png", {QPoint(155, 166)}},
      {"belinda.png", {QPoint(260, 62), QPoint(67, 60)}},
      {"glasses.png", {QPoint(168, 42), QPoint(44, 45)}},
      {"boy.png", {QPoint(109, 90), QPoint(395, 84)}},
      {"small.png", {QPoint(76, 39)}},
      {"tiny.png", {QPoint(80, 43), QPoint(161, 59)}},
  };
  for (const auto& photo : photos) {
    const QImage image =
        QImage(QStringLiteral(PATCHY_SOURCE_DIR "/test-fixtures/red-eye/") + QString::fromLatin1(photo.file))
            .convertToFormat(QImage::Format_RGB888);
    CHECK(!image.isNull());
    if (image.isNull()) {
      continue;
    }
    patchy::PixelBuffer original(image.width(), image.height(), patchy::PixelFormat::rgb8());
    for (int y = 0; y < image.height(); ++y) {
      std::memcpy(original.pixel(0, y), image.constScanLine(y), static_cast<std::size_t>(image.width()) * 3U);
    }
    auto pixels = original;
    std::vector<patchy::RedEyeMask> masks;
    const auto side = patchy::red_eye_click_box_size(image.width(), image.height());
    for (const auto pupil : photo.pupils) {
      const patchy::Rect region{pupil.x() - side / 2, pupil.y() - side / 2, side, side};
      auto mask = patchy::find_red_eye(pixels, region, pupil.x(), pupil.y(), side / 6, patchy::RedEyeOptions{});
      CHECK(!mask.empty());
      if (mask.empty()) {
        continue;
      }
      // No leak: the area stays near the size of a round pupil of its own pixel count.
      const auto limit = 2.0 * std::sqrt(static_cast<double>(mask.pupil_pixels)) + 14.0;
      CHECK(mask.bounds.width <= limit && mask.bounds.height <= limit);
      patchy::apply_red_eye(pixels, mask, patchy::RedEyeOptions{});
      masks.push_back(std::move(mask));
    }
    const auto touched = [&](int x, int y, int ring) {
      for (const auto& mask : masks) {
        for (int dy = -ring; dy <= ring; ++dy) {
          for (int dx = -ring; dx <= ring; ++dx) {
            if (mask.at(x + dx, y + dy) != 0U) {
              return true;
            }
          }
        }
      }
      return false;
    };
    int checked = 0;
    int still_red = 0;
    int glint = 0;
    int dimmed_glint = 0;
    int changed_outside = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const auto* before = original.pixel(x, y);
        const auto* after = pixels.pixel(x, y);
        if (!touched(x, y, 0)) {
          changed_outside += std::memcmp(before, after, 3) != 0 ? 1 : 0;
        }
        if (!touched(x, y, 2)) {
          continue;
        }
        ++checked;
        const int r = after[0];
        const int g = after[1];
        const int b = after[2];
        const int high = std::max(g, b);
        if (r >= 80 && r - high > 45 && r * 10 > high * 17 && std::abs(g - b) * 6 < r - std::min(g, b)) {
          ++still_red;
        }
        if (touched(x, y, 0) && std::min({before[0], before[1], before[2]}) >= 220) {
          ++glint;
          const int lum_before = before[0] + before[1] + before[2];
          const int lum_after = after[0] + after[1] + after[2];
          dimmed_glint += lum_after * 100 < lum_before * 85 ? 1 : 0;
        }
      }
    }
    std::cout << "red eye " << photo.file << ": " << still_red << " clearly red of " << checked << ", glint "
              << glint << " (" << dimmed_glint << " dimmed)\n";
    CHECK(changed_outside == 0);
    CHECK(still_red * 200 <= checked);  // at most 0.5% (lone JPEG pixels)
    CHECK(dimmed_glint == 0);
  }
}

void ui_red_eye_tool_in_healing_flyout_corrects_click_and_undoes() {
  SettingsValueRestorer pupil_restorer(QStringLiteral("tools/redEyePupilSize"));
  SettingsValueRestorer darken_restorer(QStringLiteral("tools/redEyeDarkenAmount"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("tools/redEyePupilSize"));
    settings.remove(QStringLiteral("tools/redEyeDarkenAmount"));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* healing_button = window.findChild<QToolButton*>(QStringLiteral("healingToolButton"));
  CHECK(healing_button != nullptr && healing_button->menu() != nullptr);
  auto* red_eye_action = require_action(window, "toolRedEyeAction");
  if (healing_button == nullptr || healing_button->menu() == nullptr) {
    return;
  }
  CHECK(healing_button->menu()->actions().contains(red_eye_action));
  CHECK(red_eye_action->shortcut().isEmpty());
  red_eye_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::RedEye);
  CHECK(healing_button->defaultAction() == red_eye_action);

  auto* pupil_spin = window.findChild<QSpinBox*>(QStringLiteral("redEyePupilSizeSpin"));
  auto* darken_spin = window.findChild<QSpinBox*>(QStringLiteral("redEyeDarkenAmountSpin"));
  auto* darken_slider = window.findChild<QSlider*>(QStringLiteral("redEyeDarkenAmountSlider"));
  CHECK(pupil_spin != nullptr && darken_spin != nullptr && darken_slider != nullptr);
  if (pupil_spin == nullptr || darken_spin == nullptr || darken_slider == nullptr) {
    return;
  }
  CHECK(pupil_spin->isVisible() && darken_spin->isVisible());
  CHECK(pupil_spin->value() == 50 && darken_spin->value() == 50);
  CHECK(pupil_spin->minimum() == 1 && pupil_spin->maximum() == 100);
  darken_slider->setValue(100);
  CHECK(darken_spin->value() == 100);
  CHECK(canvas->red_eye_darken_amount() == 100);
  pupil_spin->setValue(60);
  CHECK(canvas->red_eye_pupil_size() == 60);
  QTest::qWait(400);  // the debounced settings save
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/redEyeDarkenAmount")).toInt() == 100);
    CHECK(settings.value(QStringLiteral("tools/redEyePupilSize")).toInt() == 60);
  }
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  QApplication::processEvents();
  CHECK(!pupil_spin->isVisible());
  red_eye_action->trigger();
  QApplication::processEvents();
  CHECK(pupil_spin->isVisible());

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = paint_red_eye_layer(document);
  CHECK(layer_id.has_value());
  if (!layer_id.has_value()) {
    return;
  }
  canvas->document_changed();
  QApplication::processEvents();
  const auto pixel = [&](int x, int y) {
    const auto* layer = document.find_layer(*layer_id);
    const auto* px = std::as_const(*layer).pixels().pixel(x, y);
    return std::array<int, 3>{px[0], px[1], px[2]};
  };
  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto point = canvas->widget_position_for_document_point(QPoint(24, 25));
  send_mouse(*canvas, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  // Darken 100 keeps a quarter of the neutral pupil (40 -> 10); skin and the far red patch stay.
  CHECK((pixel(25, 25) == std::array<int, 3>{10, 10, 10}));
  CHECK((pixel(5, 5) == std::array<int, 3>{215, 165, 135}));
  CHECK((pixel(52, 52) == std::array<int, 3>{200, 40, 40}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK((pixel(25, 25) == std::array<int, 3>{200, 40, 40}));

  const auto from = canvas->widget_position_for_document_point(QPoint(46, 46));
  const auto to = canvas->widget_position_for_document_point(QPoint(60, 60));
  send_mouse(*canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
  send_key(*canvas, Qt::Key_Escape);
  send_mouse(*canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK((pixel(52, 52) == std::array<int, 3>{200, 40, 40}));
  send_mouse(*canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK((pixel(52, 52) == std::array<int, 3>{10, 10, 10}));
  CHECK((pixel(25, 25) == std::array<int, 3>{200, 40, 40}));
}

}  // namespace

std::vector<patchy::test::TestCase> brush_engine_stroke_tests_part2() {
  return {
      {"ui_retouch_sample_all_layers_switches_clone_and_healing_source",
       ui_retouch_sample_all_layers_switches_clone_and_healing_source},
      {"ui_retouch_sample_current_and_below_heals_empty_layer_above_photo",
       ui_retouch_sample_current_and_below_heals_empty_layer_above_photo},
      {"ui_retouch_sample_layers_migrates_legacy_setting", ui_retouch_sample_layers_migrates_legacy_setting},
      {"ui_retouch_ignore_adjustment_layers_leaves_adjustments_out_of_sample",
       ui_retouch_ignore_adjustment_layers_leaves_adjustments_out_of_sample},
      {"ui_healing_brush_modes_blend_the_healed_color", ui_healing_brush_modes_blend_the_healed_color},
      {"ui_retouch_healing_test_psd_round_trips", ui_retouch_healing_test_psd_round_trips},
      {"ui_healing_brush_heals_a_spot_wider_than_the_ring", ui_healing_brush_heals_a_spot_wider_than_the_ring},
      {"ui_healing_brush_cursor_feedback_and_ctrl_move", ui_healing_brush_cursor_feedback_and_ctrl_move},
      {"ui_paint_tool_hints_name_shared_gestures", ui_paint_tool_hints_name_shared_gestures},
      {"ui_paint_tools_ctrl_click_selects_layer_ctrl_drag_moves",
       ui_paint_tools_ctrl_click_selects_layer_ctrl_drag_moves},
      {"ui_paint_tools_ctrl_alt_drag_moves_a_copy", ui_paint_tools_ctrl_alt_drag_moves_a_copy},
      {"ui_brush_adjust_readout_is_a_hud_pill", ui_brush_adjust_readout_is_a_hud_pill},
      {"ui_brush_cursor_center_cross_is_two_tone", ui_brush_cursor_center_cross_is_two_tone},
      {"ui_healing_mode_option_persists_and_reaches_new_documents",
       ui_healing_mode_option_persists_and_reaches_new_documents},
      {"ui_spot_healing_click_heals_blemish_on_release", ui_spot_healing_click_heals_blemish_on_release},
      {"ui_red_eye_real_photos_leave_no_red_fringe", ui_red_eye_real_photos_leave_no_red_fringe},
      {"ui_red_eye_tool_in_healing_flyout_corrects_click_and_undoes",
       ui_red_eye_tool_in_healing_flyout_corrects_click_and_undoes},
      {"ui_spot_healing_escape_cancels_without_pixel_changes",
       ui_spot_healing_escape_cancels_without_pixel_changes},
      {"ui_remove_object_heals_selection_and_cycles_sources",
       ui_remove_object_heals_selection_and_cycles_sources},
      {"ui_remove_object_content_aware_restores_stripes", ui_remove_object_content_aware_restores_stripes},
      {"ui_remove_object_dialog_previews_rerolls_and_is_undoable",
       ui_remove_object_dialog_previews_rerolls_and_is_undoable},
      {"ui_remove_object_duplicate_preserves_deep_preview_pixels", ui_remove_object_duplicate_preserves_deep_preview_pixels},
      {"ui_remove_object_dialog_status_never_crops_rows", ui_remove_object_dialog_status_never_crops_rows},
      {"ui_remove_object_banner_variations_tone_and_feather", ui_remove_object_banner_variations_tone_and_feather},
      {"ui_remove_object_parallel_heal_detaches_shared_pixels",
       ui_remove_object_parallel_heal_detaches_shared_pixels},
      {"ui_remove_object_sequential_heal_detaches_after_each_tick",
       ui_remove_object_sequential_heal_detaches_after_each_tick},
      {"ui_patch_tool_enter_removes_object", ui_patch_tool_enter_removes_object},
      {"ui_patch_tool_keeps_soft_edges_against_transparency", ui_patch_tool_keeps_soft_edges_against_transparency},
      {"ui_retouch_tools_transparent_edge_gallery", ui_retouch_tools_transparent_edge_gallery},
      {"ui_patch_tool_source_drag_heals_region_on_release",
       ui_patch_tool_source_drag_heals_region_on_release},
      {"ui_patch_tool_destination_mode_copies_detail_and_moves_selection",
       ui_patch_tool_destination_mode_copies_detail_and_moves_selection},
      {"ui_patch_tool_transparent_blends_texture_only", ui_patch_tool_transparent_blends_texture_only},
      {"ui_patch_tool_click_inside_is_noop_and_escape_cancels",
       ui_patch_tool_click_inside_is_noop_and_escape_cancels},
      {"ui_patch_tool_destination_onto_contrast_adapts_tone",
       ui_patch_tool_destination_onto_contrast_adapts_tone},
      {"ui_patch_and_lasso_closed_loop_outline_still_selects",
       ui_patch_and_lasso_closed_loop_outline_still_selects},
      {"ui_spot_healing_and_patch_texture_gallery", ui_spot_healing_and_patch_texture_gallery},
      {"ui_patch_options_sync_canvas_and_persist", ui_patch_options_sync_canvas_and_persist},
      {"ui_patch_tool_source_drag_preview_leaves_original_spot",
       ui_patch_tool_source_drag_preview_leaves_original_spot},
      {"ui_content_aware_move_move_fills_old_spot_and_places_copy",
       ui_content_aware_move_move_fills_old_spot_and_places_copy},
      {"ui_content_aware_move_extend_keeps_original", ui_content_aware_move_extend_keeps_original},
      {"ui_content_aware_move_fill_skips_the_drop_region", ui_content_aware_move_fill_skips_the_drop_region},
      {"ui_content_aware_move_tool_in_flyout_escape_and_undo",
       ui_content_aware_move_tool_in_flyout_escape_and_undo},
      {"ui_content_aware_move_feather_softens_drop_edge", ui_content_aware_move_feather_softens_drop_edge},
      {"ui_content_aware_move_options_persist_and_new_layer_destination",
       ui_content_aware_move_options_persist_and_new_layer_destination},
      {"ui_content_aware_move_gallery", ui_content_aware_move_gallery},
      {"ui_content_aware_move_real_photo_sheets", ui_content_aware_move_real_photo_sheets},
      {"ui_content_aware_move_photo_fill_has_no_object_pixels", ui_content_aware_move_photo_fill_has_no_object_pixels},
  };
}
