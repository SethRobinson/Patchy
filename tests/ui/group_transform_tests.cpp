#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include <QMouseEvent>
#include <atomic>
#include <array>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
// Multi-target Free Transform: Ctrl-T on a selected folder (or a multi-layer
// selection) transforms the flattened target set with one shared delta, linked
// raster masks ride along, and the whole commit is one undo entry. The
// single-layer path stays byte-pinned by the text_transform_commit suites.
#include "core/adjustment_layer.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "core/pixel_buffer.hpp"
#include "core/smart_object.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "local_psd_fixtures.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include <QApplication>
#include <QColor>
#include <QEnterEvent>
#include <QImage>
#include <QListWidget>
#include <QPushButton>
#include <QString>
#include <QTransform>
#include <QByteArray>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

patchy::Layer* find_group_layer(std::vector<patchy::Layer>& layers, const QString& name_contains) {
  for (auto& layer : layers) {
    if (layer.kind() == patchy::LayerKind::Group &&
        QString::fromStdString(layer.name()).contains(name_contains, Qt::CaseInsensitive)) {
      return &layer;
    }
    if (layer.kind() == patchy::LayerKind::Group) {
      if (auto* found = find_group_layer(layer.children(), name_contains); found != nullptr) {
        return found;
      }
    }
  }
  return nullptr;
}

void select_layer_rows_by_id(QListWidget& list, const std::vector<patchy::LayerId>& ids) {
  list.clearSelection();
  bool first = true;
  for (int row = 0; row < list.count(); ++row) {
    auto* item = list.item(row);
    const auto id = static_cast<patchy::LayerId>(item->data(Qt::UserRole).toULongLong());
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
      continue;
    }
    if (first) {
      list.setCurrentItem(item);
      first = false;
    }
    item->setSelected(true);
  }
  QApplication::processEvents();
}

// resample_transformed_gray8: identity is byte-identical for every
// interpolation (the +0.5 pixel-center convention lands exactly on texels),
// and samples outside the source read as default_color, never 0.
void gray8_resample_identity_and_default_fill() {
  patchy::PixelBuffer source(8, 8, patchy::PixelFormat::gray8());
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      source.pixel(x, y)[0] = static_cast<std::uint8_t>(x * 30 + y * 3);
    }
  }

  for (const auto interpolation : {patchy::ui::CanvasWidget::TransformInterpolation::NearestNeighbor,
                                   patchy::ui::CanvasWidget::TransformInterpolation::Bilinear,
                                   patchy::ui::CanvasWidget::TransformInterpolation::Bicubic}) {
    const auto identity = patchy::ui::resample_transformed_gray8(source, 0, QTransform(), interpolation);
    CHECK(identity.bounds.x == 0 && identity.bounds.y == 0);
    CHECK(identity.bounds.width == 8 && identity.bounds.height == 8);
    for (std::int32_t y = 0; y < 8; ++y) {
      for (std::int32_t x = 0; x < 8; ++x) {
        CHECK(identity.pixels.pixel(x, y)[0] == source.pixel(x, y)[0]);
      }
    }
  }

  // 2x nearest duplicates each texel into a 2x2 block.
  const auto doubled = patchy::ui::resample_transformed_gray8(
      source, 0, QTransform::fromScale(2.0, 2.0),
      patchy::ui::CanvasWidget::TransformInterpolation::NearestNeighbor);
  CHECK(doubled.bounds.width == 16 && doubled.bounds.height == 16);
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < 16; ++x) {
      CHECK(doubled.pixels.pixel(x, y)[0] == source.pixel(x / 2, y / 2)[0]);
    }
  }

  // A rotation leaves the output AABB's corners outside the source; those
  // pixels must read the mask's default color for both defaults.
  QTransform rotated;
  rotated.translate(4.0, 4.0);
  rotated.rotate(45.0);
  rotated.translate(-4.0, -4.0);
  for (const std::uint8_t default_color : {std::uint8_t{0}, std::uint8_t{255}}) {
    const auto result = patchy::ui::resample_transformed_gray8(
        source, default_color, rotated, patchy::ui::CanvasWidget::TransformInterpolation::Bicubic);
    CHECK(result.pixels.pixel(0, 0)[0] == default_color);
    CHECK(result.pixels.pixel(result.bounds.width - 1, 0)[0] == default_color);
    CHECK(result.pixels.pixel(0, result.bounds.height - 1)[0] == default_color);
    CHECK(result.pixels.pixel(result.bounds.width - 1, result.bounds.height - 1)[0] == default_color);
  }
}

// Ctrl-T on a selected folder starts a multi-target session over the flattened
// leaves (nested folders included); a numeric 200% scale about the union center
// maps every member's bounds through the one shared delta, and a single Undo
// restores the whole set.
void ui_group_free_transform_scales_folder_members_together() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Arcade Folder", patchy::LayerKind::Group);
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Member",
                           solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  const auto red_id = red.id();
  red.set_bounds(patchy::Rect{40, 40, 20, 20});
  folder.add_child(std::move(red));
  patchy::Layer nested(document.allocate_layer_id(), "Nested Folder", patchy::LayerKind::Group);
  auto blue = patchy::Layer(document.allocate_layer_id(), "Blue Member",
                            solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  const auto blue_id = blue.id();
  blue.set_bounds(patchy::Rect{100, 40, 20, 20});
  nested.add_child(std::move(blue));
  folder.add_child(std::move(nested));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Group Transform Scale"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(doc, true);

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Arcade Folder"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(folder_item);
  folder_item->setSelected(true);
  QApplication::processEvents();

  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  // The box is the union of the members' content rects: (40,40)-(120,60).
  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  CHECK(std::abs(state->reference_position.x() - 80.0) < 0.51);
  CHECK(std::abs(state->reference_position.y() - 50.0) < 0.51);

  CHECK(canvas->set_transform_controls_state(state->reference_position, 200.0, 200.0, 0.0));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  // Scale 2x about (80,50): red (40,40,20,20) -> (0,30,40,40), blue
  // (100,40,20,20) -> (120,30,40,40).
  const auto* red_layer = doc.find_layer(red_id);
  const auto* blue_layer = doc.find_layer(blue_id);
  CHECK(red_layer != nullptr && blue_layer != nullptr);
  CHECK(red_layer->bounds().x == 0 && red_layer->bounds().y == 30);
  CHECK(red_layer->bounds().width == 40 && red_layer->bounds().height == 40);
  CHECK(blue_layer->bounds().x == 120 && blue_layer->bounds().y == 30);
  CHECK(blue_layer->bounds().width == 40 && blue_layer->bounds().height == 40);

  // Exactly one undo entry restores every member byte-identically.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(doc.find_layer(red_id)->bounds().x == 40 && doc.find_layer(red_id)->bounds().y == 40);
  CHECK(doc.find_layer(blue_id)->bounds().x == 100 && doc.find_layer(blue_id)->bounds().y == 40);
  const auto after_undo = patchy::ui::qimage_from_document(doc, true);
  CHECK(images_equal_rgba(before, after_undo));
}

// Ctrl-T with two sibling layers selected transforms them together with one
// shared delta (translation via the numeric reference-position field) and one
// undo entry.
void ui_multi_select_free_transform_transforms_selection_together() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Sibling",
                           solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  const auto red_id = red.id();
  red.set_bounds(patchy::Rect{30, 30, 20, 20});
  document.add_layer(std::move(red));
  auto blue = patchy::Layer(document.allocate_layer_id(), "Blue Sibling",
                            solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  const auto blue_id = blue.id();
  blue.set_bounds(patchy::Rect{90, 80, 20, 20});
  document.add_layer(std::move(blue));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Multi Select Transform"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(doc, true);

  select_layer_rows_by_id(*layer_list, {red_id, blue_id});
  CHECK(layer_list->selectedItems().size() == 2);

  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  CHECK(canvas->set_transform_controls_state(state->reference_position + QPointF(15.0, 10.0), 100.0, 100.0, 0.0));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  CHECK(doc.find_layer(red_id)->bounds().x == 45 && doc.find_layer(red_id)->bounds().y == 40);
  CHECK(doc.find_layer(blue_id)->bounds().x == 105 && doc.find_layer(blue_id)->bounds().y == 90);

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(doc.find_layer(red_id)->bounds().x == 30);
  CHECK(doc.find_layer(blue_id)->bounds().x == 90);
  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));
}

// Linked raster masks ride along with a folder transform: the folder's own
// mask, a member's linked mask, and an adjustment layer's mask all resample
// through the shared delta; an UNLINKED member mask stays put.
void ui_group_transform_resamples_linked_masks() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Masked Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  patchy::PixelBuffer folder_mask(80, 20, patchy::PixelFormat::gray8());
  folder_mask.clear(255);
  folder.set_mask(patchy::LayerMask{patchy::Rect{40, 40, 80, 20}, std::move(folder_mask), 0, false});

  auto linked = patchy::Layer(document.allocate_layer_id(), "Linked Mask Member",
                              solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  const auto linked_id = linked.id();
  linked.set_bounds(patchy::Rect{40, 40, 20, 20});
  patchy::PixelBuffer linked_mask(20, 20, patchy::PixelFormat::gray8());
  linked_mask.clear(255);
  linked.set_mask(patchy::LayerMask{patchy::Rect{40, 40, 20, 20}, std::move(linked_mask), 0, false});
  folder.add_child(std::move(linked));

  auto unlinked = patchy::Layer(document.allocate_layer_id(), "Unlinked Mask Member",
                                solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  const auto unlinked_id = unlinked.id();
  unlinked.set_bounds(patchy::Rect{100, 40, 20, 20});
  patchy::PixelBuffer unlinked_mask(20, 20, patchy::PixelFormat::gray8());
  unlinked_mask.clear(255);
  unlinked.set_mask(patchy::LayerMask{patchy::Rect{100, 40, 20, 20}, std::move(unlinked_mask), 0, false});
  patchy::set_layer_mask_linked(unlinked, false);
  folder.add_child(std::move(unlinked));

  patchy::AdjustmentSettings warm;
  warm.kind = patchy::AdjustmentKind::ColorBalance;
  warm.color_balance = patchy::ColorBalanceAdjustment{35, 0, 0};
  patchy::Layer adjustment(document.allocate_layer_id(), "Warmth", patchy::LayerKind::Adjustment);
  const auto adjustment_id = adjustment.id();
  patchy::configure_adjustment_layer(adjustment, warm);
  patchy::PixelBuffer adjustment_mask(80, 20, patchy::PixelFormat::gray8());
  adjustment_mask.clear(255);
  adjustment.set_mask(patchy::LayerMask{patchy::Rect{40, 40, 80, 20}, std::move(adjustment_mask), 0, false});
  folder.add_child(std::move(adjustment));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Group Transform Masks"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  select_layer_rows_by_id(*layer_list, {folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  CHECK(canvas->set_transform_controls_state(state->reference_position, 200.0, 200.0, 0.0));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  // Union box (40,40)-(120,60), center (80,50); 2x maps (40,40,80,20) to
  // (0,30,160,40) and (40,40,20,20) to (0,30,40,40).
  const auto* folder_layer = doc.find_layer(folder_id);
  CHECK(folder_layer != nullptr && folder_layer->mask().has_value());
  CHECK(folder_layer->mask()->bounds.x == 0 && folder_layer->mask()->bounds.y == 30);
  CHECK(folder_layer->mask()->bounds.width == 160 && folder_layer->mask()->bounds.height == 40);
  CHECK(folder_layer->mask()->pixels.pixel(80, 20)[0] == 255);

  const auto* linked_layer = doc.find_layer(linked_id);
  CHECK(linked_layer != nullptr && linked_layer->mask().has_value());
  CHECK(linked_layer->mask()->bounds.x == 0 && linked_layer->mask()->bounds.y == 30);
  CHECK(linked_layer->mask()->bounds.width == 40 && linked_layer->mask()->bounds.height == 40);
  CHECK(linked_layer->mask()->pixels.pixel(20, 20)[0] == 255);

  const auto* unlinked_layer = doc.find_layer(unlinked_id);
  CHECK(unlinked_layer != nullptr && unlinked_layer->mask().has_value());
  CHECK(unlinked_layer->mask()->bounds.x == 100 && unlinked_layer->mask()->bounds.y == 40);
  CHECK(unlinked_layer->mask()->bounds.width == 20 && unlinked_layer->mask()->bounds.height == 20);
  // The unlinked member's pixels still transformed.
  CHECK(unlinked_layer->bounds().x == 120 && unlinked_layer->bounds().y == 30);

  const auto* adjustment_layer = doc.find_layer(adjustment_id);
  CHECK(adjustment_layer != nullptr && adjustment_layer->mask().has_value());
  CHECK(adjustment_layer->mask()->bounds.x == 0 && adjustment_layer->mask()->bounds.y == 30);
  CHECK(adjustment_layer->mask()->bounds.width == 160 && adjustment_layer->mask()->bounds.height == 40);
}

// The folder's own raster and vector masks (GitHub issue 889): a session that only moves the box
// and one that turns it 90 degrees take them along, and unlinked ones stay where they are.
void ui_group_transform_carries_the_folders_own_masks() {
  for (const bool linked : {true, false}) {
    for (const double angle : {0.0, 90.0}) {
      patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
      document.add_pixel_layer("Background",
                               solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
      patchy::Layer folder(document.allocate_layer_id(), "Masked Folder", patchy::LayerKind::Group);
      const auto folder_id = folder.id();
      auto leaf = patchy::Layer(document.allocate_layer_id(), "Leaf",
                                solid_pixels(80, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
      leaf.set_bounds(patchy::Rect{40, 40, 80, 20});
      const auto leaf_id = leaf.id();
      folder.add_child(std::move(leaf));
      patchy::PixelBuffer coverage(60, 10, patchy::PixelFormat::gray8());
      coverage.clear(255);
      folder.set_mask(patchy::LayerMask{patchy::Rect{50, 45, 60, 10}, std::move(coverage), 0, false});
      patchy::set_layer_mask_linked(folder, linked);
      patchy::LiveShapeParams params;
      params.kind = patchy::LiveShapeKind::Rectangle;
      params.left = 44;
      params.top = 42;
      params.right = 116;
      params.bottom = 58;
      params.index = 0;
      patchy::populate_live_shape_box_corners(params);
      patchy::LayerVectorMask vector;
      vector.path.subpaths = patchy::generate_live_shape_subpaths(params);
      vector.unlinked = !linked;
      folder.set_vector_mask(std::move(vector));
      patchy::update_vector_mask_raster(folder, patchy::Rect{0, 0, 200, 160});
      document.add_layer(std::move(folder));

      patchy::ui::MainWindow window;
      show_window(window);
      window.add_document_session(std::move(document), QStringLiteral("Group Transform Folder Masks"));
      auto* canvas = require_canvas(window);
      auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
      CHECK(layer_list != nullptr);
      const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
      select_layer_rows_by_id(*layer_list, {folder_id});
      require_action(window, "editFreeTransformAction")->trigger();
      QApplication::processEvents();
      const auto state = canvas->transform_controls_state();
      CHECK(canvas->free_transform_is_multi_target() && state.has_value());
      if (!state.has_value()) {
        return;
      }
      CHECK(canvas->set_transform_controls_state(state->reference_position + QPointF(16, 12), 100.0, 100.0, angle));
      QApplication::processEvents();
      send_key(*canvas, Qt::Key_Return);
      QApplication::processEvents();
      CHECK(!canvas->free_transform_active());

      // The box (40,40,80,20) turns about its center, (80,50), and moves by (16,12).
      const bool turned = angle != 0.0;
      CHECK(doc.find_layer(leaf_id)->bounds() ==
            (turned ? patchy::Rect{86, 22, 20, 80} : patchy::Rect{56, 52, 80, 20}));
      const auto expected_mask = !linked  ? patchy::Rect{50, 45, 60, 10}
                                 : turned ? patchy::Rect{91, 32, 10, 60}
                                          : patchy::Rect{66, 57, 60, 10};
      const auto expected_path = !linked  ? patchy::Rect{44, 42, 72, 16}
                                 : turned ? patchy::Rect{88, 26, 16, 72}
                                          : patchy::Rect{60, 54, 72, 16};
      const auto* moved = doc.find_layer(folder_id);
      CHECK(moved != nullptr && moved->mask().has_value() && moved->vector_mask() != nullptr);
      CHECK(moved->mask()->bounds == expected_mask);
      const auto path = moved->vector_mask()->path.bounds();
      CHECK(path.has_value());
      CHECK(std::abs(path->left - expected_path.x) < 0.01 && std::abs(path->top - expected_path.y) < 0.01);
      CHECK(std::abs(path->right - expected_path.x - expected_path.width) < 0.01);
      CHECK(std::abs(path->bottom - expected_path.y - expected_path.height) < 0.01);
    }
  }
}

// Single-layer Free Transform takes a LINKED raster mask along (GitHub #13:
// rotating a masked layer rotated only the pixels), in the live preview as well
// as the commit, and trims the resampled mask back to its non-default extent
// so repeated rotations cannot balloon the buffer. An UNLINKED mask stays put.
// The preview is updated three times in one session so the second and third
// frames hit the session's cached mask crop (GitHub #15) and must still track
// the geometry.
void ui_free_transform_single_layer_rotates_linked_mask() {
  const auto run = [](bool linked) {
    patchy::Document document(200, 200, patchy::PixelFormat::rgba8());
    patchy::PixelBuffer white(200, 200, patchy::PixelFormat::rgba8());
    white.clear(255);
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Backdrop", std::move(white)));

    // 80x40 red bar centered on (100,100); the mask reveals its LEFT half only.
    patchy::PixelBuffer red(80, 40, patchy::PixelFormat::rgba8());
    for (int y = 0; y < 40; ++y) {
      for (int x = 0; x < 80; ++x) {
        auto* pixel = red.pixel(x, y);
        pixel[0] = 255;
        pixel[1] = 0;
        pixel[2] = 0;
        pixel[3] = 255;
      }
    }
    patchy::Layer bar(document.allocate_layer_id(), "Bar", std::move(red));
    bar.set_bounds(patchy::Rect{60, 80, 80, 40});
    const auto bar_id = bar.id();
    patchy::PixelBuffer mask_pixels(80, 40, patchy::PixelFormat::gray8());
    mask_pixels.clear(0);
    for (int y = 0; y < 40; ++y) {
      for (int x = 0; x < 40; ++x) {
        mask_pixels.pixel(x, y)[0] = 255;
      }
    }
    bar.set_mask(patchy::LayerMask{patchy::Rect{60, 80, 80, 40}, std::move(mask_pixels), 0, false});
    if (!linked) {
      patchy::set_layer_mask_linked(bar, false);
    }
    document.add_layer(std::move(bar));

    patchy::ui::MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Single Transform Mask"));
    auto* canvas = require_canvas(window);
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    auto& doc = patchy::ui::MainWindowTestAccess::document(window);

    select_layer_rows_by_id(*layer_list, {bar_id});
    require_action(window, "editFreeTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->free_transform_active());
    CHECK(!canvas->free_transform_is_multi_target());

    // Rotate 90 degrees clockwise about the center: the bar becomes 40x80 at
    // (80,60) and its revealed left half becomes the TOP half.
    const auto state = canvas->transform_controls_state();
    CHECK(state.has_value());
    CHECK(canvas->set_transform_controls_state(state->reference_position, 100.0, 100.0, 90.0));
    QApplication::processEvents();
    const auto is_red = [](QColor color) { return color.red() > 200 && color.green() < 60 && color.blue() < 60; };
    const auto is_white = [](QColor color) { return color.red() > 200 && color.green() > 200 && color.blue() > 200; };
    if (linked) {
      // Live preview, before the commit.
      CHECK(is_red(canvas_pixel(*canvas, QPoint(100, 75))));
      CHECK(is_white(canvas_pixel(*canvas, QPoint(100, 125))));
      // Back to the original geometry (a cache hit on the mask crop): the
      // revealed half is the LEFT half again, then rotate once more.
      CHECK(canvas->set_transform_controls_state(state->reference_position, 100.0, 100.0, 0.0));
      QApplication::processEvents();
      CHECK(is_red(canvas_pixel(*canvas, QPoint(80, 100))));
      CHECK(is_white(canvas_pixel(*canvas, QPoint(120, 100))));
      CHECK(canvas->set_transform_controls_state(state->reference_position, 100.0, 100.0, 90.0));
      QApplication::processEvents();
      CHECK(is_red(canvas_pixel(*canvas, QPoint(100, 75))));
      CHECK(is_white(canvas_pixel(*canvas, QPoint(100, 125))));
    }

    send_key(*canvas, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(!canvas->free_transform_active());

    const auto* layer = std::as_const(doc).find_layer(bar_id);
    CHECK(layer != nullptr && layer->mask().has_value());
    CHECK(layer->bounds().x == 80 && layer->bounds().y == 60);
    CHECK(layer->bounds().width == 40 && layer->bounds().height == 80);
    const auto& mask = *layer->mask();
    if (linked) {
      CHECK(mask.bounds.x == 80 && mask.bounds.y == 60);
      CHECK(mask.bounds.width == 40 && mask.bounds.height == 40);
      CHECK(mask.pixels.width() == 40 && mask.pixels.height() == 40);
      CHECK(mask.pixels.pixel(20, 20)[0] == 255);
      CHECK(mask.default_color == 0);
      CHECK(is_red(canvas_pixel(*canvas, QPoint(100, 75))));
      CHECK(is_white(canvas_pixel(*canvas, QPoint(100, 125))));
    } else {
      CHECK(mask.bounds.x == 60 && mask.bounds.y == 80);
      CHECK(mask.bounds.width == 80 && mask.bounds.height == 40);
    }

    // One undo entry restores pixels and mask together.
    patchy::ui::MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    const auto* restored = std::as_const(doc).find_layer(bar_id);
    CHECK(restored != nullptr && restored->mask().has_value());
    CHECK(restored->bounds().x == 60 && restored->bounds().width == 80);
    CHECK(restored->mask()->bounds.x == 60 && restored->mask()->bounds.width == 80);
  };
  run(true);
  run(false);
}

// A position-locked member or an unparsed smart object member (no placement
// quad to ride the transform) refuses the whole folder session; scaling the
// rest of a folder around a pinned member would tear the artwork apart. A
// preview-locked-but-PARSED smart object member (warp/non-affine/external)
// does NOT refuse: its quads map per corner like Photoshop.
void ui_group_transform_refuses_locked_and_unparsed_members() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer locked_folder(document.allocate_layer_id(), "Locked Folder", patchy::LayerKind::Group);
  const auto locked_folder_id = locked_folder.id();
  auto locked = patchy::Layer(document.allocate_layer_id(), "Locked Member",
                              solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  locked.set_bounds(patchy::Rect{40, 40, 20, 20});
  patchy::set_layer_lock_flags(locked, patchy::kLayerLockPosition);
  locked_folder.add_child(std::move(locked));
  auto free_member = patchy::Layer(document.allocate_layer_id(), "Free Member",
                                   solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  free_member.set_bounds(patchy::Rect{100, 40, 20, 20});
  locked_folder.add_child(std::move(free_member));
  document.add_layer(std::move(locked_folder));

  patchy::Layer so_folder(document.allocate_layer_id(), "Preview Locked Folder", patchy::LayerKind::Group);
  const auto so_folder_id = so_folder.id();
  auto placed = patchy::Layer(document.allocate_layer_id(), "Preview Locked SO",
                              solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 180, 90)));
  placed.set_bounds(patchy::Rect{40, 100, 20, 20});
  patchy::SmartObjectPlacement placement;
  placement.uuid = "test-preview-locked";
  placement.transform = {40.0, 100.0, 60.0, 100.0, 60.0, 120.0, 40.0, 120.0};
  placement.width = 20.0;
  placement.height = 20.0;
  patchy::set_layer_smart_object_metadata(placed, placement, "test-preview-locked", "SoLd", "warp",
                                          "photoshop");
  so_folder.add_child(std::move(placed));
  document.add_layer(std::move(so_folder));

  patchy::Layer unparsed_folder(document.allocate_layer_id(), "Unparsed Folder", patchy::LayerKind::Group);
  const auto unparsed_folder_id = unparsed_folder.id();
  auto unparsed = patchy::Layer(document.allocate_layer_id(), "Unparsed SO",
                                solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(200, 160, 40)));
  unparsed.set_bounds(patchy::Rect{100, 100, 20, 20});
  patchy::SmartObjectPlacement unparsed_placement;
  unparsed_placement.transform = {100.0, 100.0, 120.0, 100.0, 120.0, 120.0, 100.0, 120.0};
  patchy::set_layer_smart_object_metadata(unparsed, unparsed_placement, "", "SoLd", "unparsed",
                                          "photoshop");
  unparsed_folder.add_child(std::move(unparsed));
  document.add_layer(std::move(unparsed_folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Group Transform Refusals"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(doc, true);

  select_layer_rows_by_id(*layer_list, {locked_folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  select_layer_rows_by_id(*layer_list, {unparsed_folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  // The preview-locked-but-parsed member starts a session instead.
  select_layer_rows_by_id(*layer_list, {so_folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));
}

// During a folder session the options-bar warp toggle grays out and
// begin_warp_transform refuses while KEEPING the session alive; Esc cancels
// without touching the document.
void ui_group_transform_session_disables_warp_and_esc_cancels() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer folder(document.allocate_layer_id(), "Warp Refusal Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Member",
                           solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  red.set_bounds(patchy::Rect{40, 40, 20, 20});
  folder.add_child(std::move(red));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Group Transform Warp Refusal"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(doc, true);

  select_layer_rows_by_id(*layer_list, {folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  auto* warp_button = window.findChild<QPushButton*>(QStringLiteral("transformWarpModeButton"));
  CHECK(warp_button != nullptr);
  CHECK(!warp_button->isEnabled());

  CHECK(!canvas->begin_warp_transform());
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));
}

// Re-emitting the same folder selection (panel refreshes re-push it) keeps the
// session alive; selecting a different layer commits it.
void ui_group_transform_selection_reemission_keeps_session() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer folder(document.allocate_layer_id(), "Sticky Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Member",
                           solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  red.set_bounds(patchy::Rect{40, 40, 20, 20});
  folder.add_child(std::move(red));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Group Transform Teardown"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  select_layer_rows_by_id(*layer_list, {folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  // The same selection pushed again keeps the session.
  canvas->set_selected_layer_ids({folder_id});
  CHECK(canvas->free_transform_active());

  // Selecting another layer commits (ends) it.
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(background_item);
  background_item->setSelected(true);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
}

// Show Transform Controls with the Move tool frames a selected folder or a
// multi-layer selection (the flattened target union, matching the session a
// handle grab starts) without needing Ctrl-T; grabbing a corner starts the
// multi session, Esc cancels untouched, and a folder whose session would
// refuse (position-locked member) shows no box.
void ui_move_passive_transform_controls_frame_folder_and_multi_selection() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Passive Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Member",
                           solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  const auto red_id = red.id();
  red.set_bounds(patchy::Rect{40, 40, 20, 20});
  folder.add_child(std::move(red));
  auto blue = patchy::Layer(document.allocate_layer_id(), "Blue Member",
                            solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  const auto blue_id = blue.id();
  blue.set_bounds(patchy::Rect{100, 40, 20, 20});
  folder.add_child(std::move(blue));
  document.add_layer(std::move(folder));

  patchy::Layer locked_folder(document.allocate_layer_id(), "Locked Folder", patchy::LayerKind::Group);
  const auto locked_folder_id = locked_folder.id();
  auto locked = patchy::Layer(document.allocate_layer_id(), "Locked Member",
                              solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 180, 90)));
  locked.set_bounds(patchy::Rect{40, 100, 20, 20});
  patchy::set_layer_lock_flags(locked, patchy::kLayerLockPosition);
  locked_folder.add_child(std::move(locked));
  document.add_layer(std::move(locked_folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Passive Group Controls"));
  auto* canvas = require_canvas(window);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(doc, true);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  canvas->set_selected_layer_ids({folder_id});
  QApplication::processEvents();

  // Union of the members' content rects: (40,40)-(120,60), center (80,50).
  const auto passive = canvas->transform_controls_state();
  CHECK(passive.has_value());
  CHECK(!passive->active);
  CHECK(std::abs(passive->reference_position.x() - 80.0) < 0.51);
  CHECK(std::abs(passive->reference_position.y() - 50.0) < 0.51);

  const auto corner = canvas->widget_position_for_document_point(QPoint(120, 60));
  send_mouse(*canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
  CHECK(canvas->cursor().shape() == Qt::SizeFDiagCursor);

  // Grabbing the corner starts the multi session without Ctrl-T.
  send_mouse(*canvas, QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton);
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());
  send_mouse(*canvas, QEvent::MouseMove, corner + QPoint(10, 8), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, corner + QPoint(10, 8), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));

  // A multi-layer selection of the two members frames the same union.
  canvas->set_selected_layer_ids({red_id, blue_id});
  QApplication::processEvents();
  const auto multi = canvas->transform_controls_state();
  CHECK(multi.has_value());
  CHECK(!multi->active);
  CHECK(std::abs(multi->reference_position.x() - 80.0) < 0.51);
  CHECK(std::abs(multi->reference_position.y() - 50.0) < 0.51);

  // A folder whose session would refuse shows no box.
  canvas->set_selected_layer_ids({locked_folder_id});
  QApplication::processEvents();
  CHECK(!canvas->transform_controls_state().has_value());
}

void ui_move_nudge_refreshes_stationary_hover_outline() {
  for (const bool auto_select : {false, true}) {
    patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
    auto& background = document.add_pixel_layer(
        "Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    patchy::set_layer_locks_position(background, true);
    patchy::Layer target(document.allocate_layer_id(), "Nudge Target",
                         solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(25, 25, 25)));
    const auto target_id = target.id();
    target.set_bounds(patchy::Rect{70, 40, 40, 30});
    document.add_layer(std::move(target));
    document.set_active_layer(target_id);

    patchy::ui::CanvasWidget canvas;
    canvas.resize(660, 480);
    canvas.set_document(&document);
    canvas.set_zoom(3.0);
    canvas.set_tool(patchy::ui::CanvasTool::Move);
    canvas.set_auto_select_layer(auto_select);
    canvas.set_show_transform_controls(false);
    canvas.show();
    QApplication::processEvents();
    const auto hover = canvas.widget_position_for_document_point(QPoint(90, 55));
    QEnterEvent enter(hover, hover, canvas.mapToGlobal(hover));
    QApplication::sendEvent(&canvas, &enter);
    send_mouse(canvas, QEvent::MouseMove, hover, Qt::NoButton, Qt::NoButton);
    CHECK(canvas.underMouse());

    const QColor outline_color(95, 170, 255);
    const auto left_edge_pixels = [&](int x) {
      const QRect edge(canvas.widget_position_for_document_point(QPoint(x, 44)),
                       canvas.widget_position_for_document_point(QPoint(x, 66)));
      return count_pixels_close(canvas.grab().toImage(), edge.adjusted(-1, 0, 1, 0), outline_color, 18);
    };
    CHECK(left_edge_pixels(70) > 20);
    send_key(canvas, Qt::Key_Right);
    CHECK(left_edge_pixels(71) > 20);
    CHECK(left_edge_pixels(70) == 0);
    send_key(canvas, Qt::Key_Right, Qt::ShiftModifier);
    CHECK(left_edge_pixels(81) > 20);
    CHECK(left_edge_pixels(71) == 0);
    save_widget_artifact("ui_move_nudge_hover_outline", canvas);

    // Moving beyond the stationary pointer clears the hover; returning under
    // it restores the outline without needing a mouse event.
    send_key(canvas, Qt::Key_Right, Qt::ShiftModifier);
    CHECK(left_edge_pixels(81) == 0);
    CHECK(left_edge_pixels(91) == 0);
    send_key(canvas, Qt::Key_Left, Qt::ShiftModifier);
    CHECK(left_edge_pixels(81) > 20);
    CHECK(std::as_const(document).find_layer(target_id)->bounds().x == 81);

    // Keyboard focus can stay on the canvas after the pointer leaves it.
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(&canvas, &leave);
    CHECK(!canvas.underMouse());
    send_key(canvas, Qt::Key_Left);
    CHECK(left_edge_pixels(80) == 0);
    CHECK(left_edge_pixels(81) == 0);
  }
}

// GitHub issue 656: with one layer of a link group selected, a Move nudge, a Move drag and Free
// Transform take the whole group, as if it were selected; a position-locked partner stays put
// for the Move tool (its lock rule), and an Auto-Select pick of a linked layer drags its group.
void ui_linked_layers_move_nudge_drag_and_free_transform_together() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto add_square = [&document](const char* name, patchy::Rect rect, QColor color) {
    patchy::Layer layer(document.allocate_layer_id(), name,
                        solid_pixels(rect.width, rect.height, patchy::PixelFormat::rgba8(), color));
    layer.set_bounds(rect);
    return document.add_layer(std::move(layer)).id();
  };
  const auto red_id = add_square("Red", patchy::Rect{30, 30, 20, 20}, QColor(230, 30, 30));
  const auto blue_id = add_square("Blue", patchy::Rect{90, 80, 20, 20}, QColor(20, 90, 240));
  const auto green_id = add_square("Green", patchy::Rect{150, 20, 20, 20}, QColor(30, 160, 60));
  CHECK(patchy::link_layers(document.layers(), {red_id, blue_id}));
  document.set_active_layer(red_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Linked Move"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto x_of = [&doc](patchy::LayerId id) { return std::as_const(doc).find_layer(id)->bounds().x; };
  const auto y_of = [&doc](patchy::LayerId id) { return std::as_const(doc).find_layer(id)->bounds().y; };
  select_layer_rows_by_id(*layer_list, {red_id});
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);
  QApplication::processEvents();
  canvas->setFocus();

  // Arrow-key nudge.
  send_key(*canvas, Qt::Key_Right);
  QApplication::processEvents();
  CHECK(x_of(red_id) == 31 && x_of(blue_id) == 91 && x_of(green_id) == 150);

  // A drag with Auto-Select off moves the selection and its link group.
  const auto from = canvas->widget_position_for_document_point(QPoint(100, 120));
  const auto to = canvas->widget_position_for_document_point(QPoint(110, 125));
  send_mouse(*canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(x_of(red_id) == 41 && y_of(red_id) == 35);
  CHECK(x_of(blue_id) == 101 && y_of(blue_id) == 85);
  CHECK(x_of(green_id) == 150 && y_of(green_id) == 20);

  // Auto-Select: picking the unselected linked layer drags both.
  select_layer_rows_by_id(*layer_list, {green_id});
  canvas->set_auto_select_layer(true);
  QApplication::processEvents();
  const auto blue_from = canvas->widget_position_for_document_point(QPoint(110, 95));
  const auto blue_to = canvas->widget_position_for_document_point(QPoint(98, 95));
  send_mouse(*canvas, QEvent::MouseButtonPress, blue_from, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, (blue_from + blue_to) / 2, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, blue_to, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, blue_to, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(x_of(blue_id) == 89);
  CHECK(x_of(red_id) == 29);
  CHECK(x_of(green_id) == 150);
  canvas->set_auto_select_layer(false);

  // Free Transform on one linked layer is a multi-target session over the group.
  select_layer_rows_by_id(*layer_list, {red_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());
  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  if (state.has_value()) {
    CHECK(canvas->set_transform_controls_state(state->reference_position + QPointF(4.0, 6.0), 100.0, 100.0, 0.0));
  }
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  CHECK(x_of(red_id) == 33 && y_of(red_id) == 41);
  CHECK(x_of(blue_id) == 93 && y_of(blue_id) == 91);
  CHECK(x_of(green_id) == 150);

  // A position-locked partner stays put while the rest of the group moves.
  patchy::set_layer_locks_position(*doc.find_layer(blue_id), true);
  select_layer_rows_by_id(*layer_list, {red_id});
  canvas->setFocus();
  send_key(*canvas, Qt::Key_Down);
  QApplication::processEvents();
  CHECK(y_of(red_id) == 42 && y_of(blue_id) == 91);

  // With a pixel selection, Free Transform takes the selected pixels of the one layer.
  patchy::set_layer_locks_position(*doc.find_layer(blue_id), false);
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();
  select_layer_rows_by_id(*layer_list, {red_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(!canvas->free_transform_is_multi_target());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
}

namespace {

void send_held_arrow(QWidget& widget, int key, int repeats, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  send_key_press(widget, key, modifiers);
  for (int i = 0; i < repeats; ++i) {
    QKeyEvent repeat(QEvent::KeyPress, key, modifiers, QString(), true);
    QApplication::sendEvent(&widget, &repeat);
    QApplication::processEvents();
  }
  send_key_release(widget, key, modifiers);
}

}  // namespace

// GitHub issue 659: holding an arrow keeps nudging the layer (key auto-repeat), and the
// whole hold is one undo step; a new press after the release is a new step.
void ui_move_held_arrow_nudges_layer_as_one_undo_step() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer square(document.allocate_layer_id(), "Square",
                       solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  square.set_bounds(patchy::Rect{40, 50, 20, 20});
  const auto square_id = document.add_layer(std::move(square)).id();
  document.set_active_layer(square_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Held Nudge"));
  auto* canvas = require_canvas(window);
  auto* undo_action = require_action_by_text(window, QStringLiteral("Undo"));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_snap_enabled(false);
  QApplication::processEvents();
  canvas->setFocus();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto origin = [&doc, square_id] {
    const auto bounds = std::as_const(doc).find_layer(square_id)->bounds();
    return QPoint(bounds.x, bounds.y);
  };
  const auto depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  send_held_arrow(*canvas, Qt::Key_Right, 4);
  CHECK(origin() == QPoint(45, 50));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 1);

  // Shift+held arrow repeats 10 px steps; a new press is a new step.
  send_held_arrow(*canvas, Qt::Key_Down, 2, Qt::ShiftModifier);
  CHECK(origin() == QPoint(45, 80));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 2);

  undo_action->trigger();
  QApplication::processEvents();
  CHECK(origin() == QPoint(45, 50));
  undo_action->trigger();
  QApplication::processEvents();
  CHECK(origin() == QPoint(40, 50));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth_before);

  // An edit recorded mid-hold ends the fold: the repeats after it push their own step,
  // so undoing never takes the other edit back with the nudges.
  send_key_press(*canvas, Qt::Key_Left);
  CHECK(origin() == QPoint(39, 50));
  patchy::ui::MainWindowTestAccess::push_undo_snapshot(window, QStringLiteral("Other edit"));
  for (int i = 0; i < 2; ++i) {
    QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier, QString(), true);
    QApplication::sendEvent(canvas, &repeat);
    QApplication::processEvents();
  }
  send_key_release(*canvas, Qt::Key_Left);
  CHECK(origin() == QPoint(37, 50));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 3);
  undo_action->trigger();
  QApplication::processEvents();
  CHECK(origin() == QPoint(39, 50));
}

// The same hold with a link group (GitHub issues 656, 659): every linked layer follows each
// repeat and one undo puts them all back.
void ui_move_held_arrow_nudges_linked_layers_as_one_undo_step() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto add_square = [&document](const char* name, patchy::Rect rect, QColor color) {
    patchy::Layer layer(document.allocate_layer_id(), name,
                        solid_pixels(rect.width, rect.height, patchy::PixelFormat::rgba8(), color));
    layer.set_bounds(rect);
    return document.add_layer(std::move(layer)).id();
  };
  const auto red_id = add_square("Red", patchy::Rect{30, 30, 20, 20}, QColor(230, 30, 30));
  const auto blue_id = add_square("Blue", patchy::Rect{90, 80, 20, 20}, QColor(20, 90, 240));
  const auto green_id = add_square("Green", patchy::Rect{150, 20, 20, 20}, QColor(30, 160, 60));
  CHECK(patchy::link_layers(document.layers(), {red_id, blue_id}));
  document.set_active_layer(red_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Held Linked Nudge"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto* undo_action = require_action_by_text(window, QStringLiteral("Undo"));
  select_layer_rows_by_id(*layer_list, {red_id});
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_snap_enabled(false);
  QApplication::processEvents();
  canvas->setFocus();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto y_of = [&doc](patchy::LayerId id) { return std::as_const(doc).find_layer(id)->bounds().y; };
  const auto depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  send_held_arrow(*canvas, Qt::Key_Up, 5);
  CHECK(y_of(red_id) == 24 && y_of(blue_id) == 74 && y_of(green_id) == 20);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 1);

  undo_action->trigger();
  QApplication::processEvents();
  CHECK(y_of(red_id) == 30 && y_of(blue_id) == 80 && y_of(green_id) == 20);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth_before);
}

void ui_layer_and_free_transform_nudges_accept_keypad_modifier() {
  for (const bool transforming : {false, true}) {
    for (const auto keypad : {Qt::NoModifier, Qt::KeypadModifier}) {
      patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
      patchy::Layer target(document.allocate_layer_id(), "Nudge Target",
                           solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(25, 25, 25)));
      const auto target_id = target.id();
      target.set_bounds(patchy::Rect{70, 40, 40, 30});
      document.add_layer(std::move(target));
      document.set_active_layer(target_id);
      patchy::ui::CanvasWidget canvas;
      canvas.resize(660, 480);
      canvas.set_document(&document);
      canvas.set_tool(patchy::ui::CanvasTool::Move);
      canvas.set_show_transform_controls(true);
      canvas.show();
      QApplication::processEvents();
      if (transforming) {
        CHECK(canvas.begin_free_transform());
      }
      const auto before = canvas.transform_controls_state();
      CHECK(before.has_value());
      const auto check_offset = [&](QPoint offset) {
        const auto state = canvas.transform_controls_state();
        CHECK(state.has_value());
        CHECK(state->reference_position == before->reference_position + QPointF(offset));
        if (transforming) {
          CHECK(std::as_const(document).find_layer(target_id)->bounds().x == 70);
          CHECK(std::as_const(document).find_layer(target_id)->bounds().y == 40);
        }
      };
      send_key(canvas, Qt::Key_Right, keypad);
      check_offset(QPoint(1, 0));
      send_key(canvas, Qt::Key_Down, keypad | Qt::ShiftModifier);
      check_offset(QPoint(1, 10));
      send_key(canvas, Qt::Key_Left, keypad);
      check_offset(QPoint(0, 10));
      send_key(canvas, Qt::Key_Up, keypad | Qt::ShiftModifier);
      check_offset(QPoint());

      // Only the keypad flag is incidental; actual command modifiers must
      // continue to block an ordinary nudge.
      for (const auto modifier : {Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier}) {
        send_key(canvas, Qt::Key_Right, keypad | modifier);
        check_offset(QPoint());
      }
      if (transforming) {
        send_key(canvas, Qt::Key_Escape);
      }
    }
  }
}

// A Move-tool double-click never starts Free Transform, and during a session it
// applies the transform only inside the box (GitHub issue 225, like Enter). Each
// double-click replays the full sequence Qt delivers (press, release,
// double-click, release). Off the box it is a second press that keeps the
// session. The first click of the one inside is a motionless press, which must
// not nudge the box: it sits on a half pixel (the drag start rounds like the
// end) 4 px inside the layer's pre-session right edge at 60, within snap
// tolerance (the session's own layers are not snap targets).
void ui_move_double_click_commits_free_transform_inside_box() {
  patchy::Document document(200, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto red = patchy::Layer(document.allocate_layer_id(), "Red",
                           solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  const auto red_id = red.id();
  red.set_bounds(patchy::Rect{40, 40, 20, 20});
  document.add_layer(std::move(red));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Move Double Click"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_zoom(1.0);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_show_transform_controls(false);
  select_layer_rows_by_id(*layer_list, {red_id});
  QApplication::processEvents();

  // Fractional widget positions map to exact document coordinates whatever
  // the centred pan is, so the geometry below is deterministic.
  const auto send_mouse_f = [&](QEvent::Type type, QPointF document_point, Qt::MouseButton button,
                                Qt::MouseButtons buttons) {
    const auto position = canvas->widget_position_f(document_point);
    QMouseEvent event(type, position, canvas->mapToGlobal(position.toPoint()), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(canvas, &event);
    QApplication::processEvents();
  };
  const auto double_click = [&](QPointF document_point) {
    send_mouse_f(QEvent::MouseButtonPress, document_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse_f(QEvent::MouseButtonRelease, document_point, Qt::LeftButton, Qt::NoButton);
    send_mouse_f(QEvent::MouseButtonDblClick, document_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse_f(QEvent::MouseButtonRelease, document_point, Qt::LeftButton, Qt::NoButton);
  };

  // On the selected layer, with the passive controls hidden or shown: no session.
  double_click(QPointF(50.0, 50.0));
  CHECK(!canvas->free_transform_active());
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  double_click(QPointF(50.0, 50.0));
  CHECK(!canvas->free_transform_active());
  canvas->set_show_transform_controls(false);
  QApplication::processEvents();
  const auto* unmoved = doc.find_layer(red_id);
  CHECK(unmoved != nullptr);
  if (unmoved != nullptr) {
    CHECK(unmoved->bounds().x == 40);
    CHECK(unmoved->bounds().y == 40);
  }

  // Drag the bottom-right handle out by 10 px; a double-click off the box keeps
  // the session, and one inside commits a 30 x 30 layer at the same origin.
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  send_mouse_f(QEvent::MouseButtonPress, QPointF(60.0, 60.0), Qt::LeftButton, Qt::LeftButton);
  send_mouse_f(QEvent::MouseMove, QPointF(70.0, 70.0), Qt::NoButton, Qt::LeftButton);
  send_mouse_f(QEvent::MouseButtonRelease, QPointF(70.0, 70.0), Qt::LeftButton, Qt::NoButton);
  CHECK(canvas->free_transform_active());
  double_click(QPointF(150.0, 120.0));
  CHECK(canvas->free_transform_active());
  double_click(QPointF(55.5, 55.5));
  CHECK(!canvas->free_transform_active());
  const auto* committed = doc.find_layer(red_id);
  CHECK(committed != nullptr);
  if (committed != nullptr) {
    CHECK(committed->bounds().x == 40);
    CHECK(committed->bounds().y == 40);
    CHECK(committed->bounds().width == 30);
    CHECK(committed->bounds().height == 30);
  }
}

// The reported repro: the pinball PSD's folder must accept Ctrl-T, scale, and
// restore byte-identically on one Undo.
void ui_pinball_folder_free_transform_end_to_end() {
  const auto path = patchy::test::local_psd_fixture_path("pinball_from_photoshop.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Pinball Group Transform"));
  accept_missing_psd_text_font_warning_if_present();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  auto* folder = find_group_layer(doc.layers(), QStringLiteral("EFFECT"));
  if (folder == nullptr) {
    folder = find_group_layer(doc.layers(), QStringLiteral("ARCADE"));
  }
  CHECK(folder != nullptr);
  const auto folder_id = folder->id();

  const auto before = patchy::ui::qimage_from_document(doc, true);

  select_layer_rows_by_id(*layer_list, {folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  // The reported bug: this used to fail with "Select a pixel layer to transform".
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  CHECK(canvas->set_transform_controls_state(state->reference_position, 110.0, 110.0, 0.0));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  const auto after = patchy::ui::qimage_from_document(doc, true);
  CHECK(!images_equal_rgba(before, after));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));
}

// The first perspective-placed smart object (nonAffineTransform differing from Trnf).
patchy::Layer* find_perspective_smart_object(std::vector<patchy::Layer>& layers) {
  for (auto& layer : layers) {
    if (layer.kind() == patchy::LayerKind::Group) {
      if (auto* found = find_perspective_smart_object(layer.children()); found != nullptr) {
        return found;
      }
      continue;
    }
    if (const auto placement = patchy::smart_object_placement_from_layer(layer);
        placement.has_value() && placement->non_affine_transform.has_value()) {
      return &layer;
    }
  }
  return nullptr;
}

// The reported repro: selecting EVERY row in the retronight poster (which
// contains perspective-placed smart objects) and hitting Ctrl-T must transform
// everything together like Photoshop. The perspective smart objects'
// nonAffineTransform quads map per corner through the shared delta (Trnf stays
// their bounding box, which a uniform scale maps per corner too), and one Undo
// restores the whole document byte-identically.
void ui_select_all_free_transform_transforms_retronight_poster() {
  const auto path = patchy::test::local_psd_fixture_path("pinball_retronight_poster_a3.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Retronight Select All"));
  accept_missing_psd_text_font_warning_if_present();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  auto* grid = find_perspective_smart_object(doc.layers());
  CHECK(grid != nullptr);
  const auto grid_id = grid->id();
  const auto placement_before = patchy::smart_object_placement_from_layer(*grid);
  CHECK(placement_before.has_value());
  CHECK(placement_before->non_affine_transform.has_value());
  const auto before = patchy::ui::qimage_from_document(doc, true);

  layer_list->selectAll();
  QApplication::processEvents();
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  // The reported bug: this used to refuse with "Select a pixel layer to transform".
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  const auto center = state->reference_position;
  CHECK(canvas->set_transform_controls_state(center, 150.0, 150.0, 0.0));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  // Both stored quads scaled 1.5x about the session box center.
  const auto* grid_after = doc.find_layer(grid_id);
  CHECK(grid_after != nullptr);
  const auto placement_after = patchy::smart_object_placement_from_layer(*grid_after);
  CHECK(placement_after.has_value());
  CHECK(placement_after->non_affine_transform.has_value());
  const auto expect_scaled = [](double before_value, double after_value, double center_value) {
    CHECK(std::abs(after_value - (center_value + (before_value - center_value) * 1.5)) < 0.01);
  };
  for (std::size_t i = 0; i < 8U; i += 2U) {
    expect_scaled(placement_before->transform[i], placement_after->transform[i], center.x());
    expect_scaled(placement_before->transform[i + 1U], placement_after->transform[i + 1U], center.y());
    expect_scaled((*placement_before->non_affine_transform)[i], (*placement_after->non_affine_transform)[i],
                  center.x());
    expect_scaled((*placement_before->non_affine_transform)[i + 1U],
                  (*placement_after->non_affine_transform)[i + 1U], center.y());
  }

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));

  // A single selected perspective smart object is editable now (GitHub issue
  // 225), so it takes the single-layer path. The GRID row sits inside
  // collapsed folders, so push the selection directly.
  canvas->set_selected_layer_ids({grid_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(!canvas->free_transform_is_multi_target());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
}

// Committing a transform whose full refresh defers to the async recomposite
// (>= 200 layers routes full invalidations there) used to flash the
// pre-commit frame: the commit tore down the preview and the next paints drew
// the stale render cache with the group at its OLD geometry until the worker
// landed. The commit now keeps its final preview frame on screen (the commit
// hold), so the very first post-commit paint already shows the new geometry.
void ui_group_transform_commit_deferred_refresh_never_shows_old_geometry() {
  patchy::Document document(220, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(220, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  // Push the layer count over the async-defer gate (kDeferFullRefreshMinLayers)
  // with tiny corner fillers so composites stay cheap.
  for (int i = 0; i < 205; ++i) {
    auto filler = patchy::Layer(document.allocate_layer_id(), "Filler",
                                solid_pixels(1, 1, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    filler.set_bounds(patchy::Rect{0, 0, 1, 1});
    document.add_layer(std::move(filler));
  }
  patchy::Layer folder(document.allocate_layer_id(), "Cover Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Cover",
                           solid_pixels(200, 140, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  // More than half the canvas, so the commit's dirty rect routes to the full
  // invalidation instead of the synchronous region patch.
  red.set_bounds(patchy::Rect{10, 10, 200, 140});
  folder.add_child(std::move(red));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Deferred Commit Hold"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  const auto settle = [&] {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas->render_settled());
  };
  QApplication::processEvents();
  settle();

  canvas->set_selected_layer_ids({folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());

  // Numeric 50% about the center (110, 80): (10,10,200,140) -> (60,45,100,70).
  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  CHECK(canvas->set_transform_controls_state(state->reference_position, 50.0, 50.0, 0.0));
  QApplication::processEvents();

  // Slow the deferred recomposite so the post-commit window is observable,
  // then commit WITHOUT processing events: render_widget_image paints
  // synchronously, and the async result can only install from the event loop.
  EnvironmentVariableRestorer restore_render_delay("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS");
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("250"));
  send_key(*canvas, Qt::Key_Return);
  CHECK(!canvas->free_transform_active());
  CHECK(!canvas->render_settled());

  const auto immediate = render_widget_image(*canvas);
  const auto probe = [&](QPoint document_point) {
    return immediate.pixelColor(canvas->widget_position_for_document_point(document_point));
  };
  // Outside the new bounds but inside the old ones: pre-fix these still showed
  // the stale old-size red frame.
  CHECK(color_close(probe(QPoint(30, 30)), QColor(Qt::white), 8));
  CHECK(color_close(probe(QPoint(180, 130)), QColor(Qt::white), 8));
  // Inside the new bounds: the held frame shows the scaled-down group.
  CHECK(color_close(probe(QPoint(110, 80)), QColor(230, 30, 30), 8));
  CHECK(color_close(probe(QPoint(70, 50)), QColor(230, 30, 30), 8));

  // Let the accurate recomposite land and re-check the same pixels.
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
  settle();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(30, 30)), QColor(Qt::white), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(180, 130)), QColor(Qt::white), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(110, 80)), QColor(230, 30, 30), 8));
}


patchy::Layer* find_leaf_layer(std::vector<patchy::Layer>& layers, const QString& name) {
  for (auto& layer : layers) {
    if (layer.kind() == patchy::LayerKind::Group) {
      if (auto* found = find_leaf_layer(layer.children(), name); found != nullptr) {
        return found;
      }
      continue;
    }
    if (QString::fromStdString(layer.name()) == name) {
      return &layer;
    }
  }
  return nullptr;
}

// The reported repro (September 2026): the bath-controls PSD's "Group 1" holds
// CS6-era stroke-only shape layers ("Rounded Rectangle 1" and copies: vmsk +
// vstk with fillEnabled false + vscg, no fill block). The reader used to
// vector-lock them, and one locked leaf refuses the whole multi-target session,
// so Ctrl-T on the folder or on any selection holding one showed no handles.
void ui_group_transform_folder_with_stroke_only_shape_layers_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("bath-controls-stroke-only-shapes.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Bath Controls Group Transform"));
  accept_missing_psd_text_font_warning_if_present();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  auto* folder = find_group_layer(doc.layers(), QStringLiteral("Group 1"));
  auto* rounded = find_leaf_layer(doc.layers(), QStringLiteral("Rounded Rectangle 1"));
  auto* plain = find_leaf_layer(doc.layers(), QStringLiteral("Layer 1"));
  CHECK(folder != nullptr && rounded != nullptr && plain != nullptr);
  if (folder == nullptr || rounded == nullptr || plain == nullptr) {
    return;
  }
  CHECK(rounded->vector_shape() != nullptr);
  CHECK(patchy::vector_lock_reason(*rounded).empty());
  const auto folder_id = folder->id();
  const auto rounded_id = rounded->id();
  const auto plain_id = plain->id();
  const auto before = patchy::ui::qimage_from_document(doc, true);

  // The folder: a multi-target session that scales, commits, and undoes.
  select_layer_rows_by_id(*layer_list, {folder_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());
  const auto state = canvas->transform_controls_state();
  CHECK(state.has_value());
  if (!state.has_value()) {
    return;
  }
  CHECK(canvas->set_transform_controls_state(state->reference_position, 110.0, 110.0, 0.0));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  const auto after = patchy::ui::qimage_from_document(doc, true);
  CHECK(!images_equal_rgba(before, after));
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(doc, true)));

  // A multi-selection holding the shape layer. Its row sits inside a folder
  // that may be collapsed, so push the selection directly.
  canvas->set_selected_layer_ids({rounded_id, plain_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(canvas->free_transform_is_multi_target());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  // The shape layer alone takes the single-layer path.
  canvas->set_selected_layer_ids({rounded_id});
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(!canvas->free_transform_is_multi_target());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
}

// The appended cubic variants: Smoother and Sharper are distinct kernels from Bicubic
// (a step edge resamples to different ramps), flat color stays flat under all three,
// and Automatic resolves by output area (Smoother at 2x, Sharper at 0.5x, Bicubic at
// 1:1) for both the RGBA and the gray8 sampler.
void transform_resample_cubic_variants_and_automatic() {
  using Interpolation = patchy::ui::CanvasWidget::TransformInterpolation;
  QImage source(8, 8, QImage::Format_RGBA8888);
  for (int y = 0; y < 8; ++y) {
    auto* row = source.scanLine(y);
    for (int x = 0; x < 8; ++x) {
      const std::uint8_t value = x < 4 ? 40 : 220;
      row[x * 4] = row[x * 4 + 1] = row[x * 4 + 2] = value;
      row[x * 4 + 3] = 255;
    }
  }
  patchy::PixelBuffer gray(8, 8, patchy::PixelFormat::gray8());
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      gray.pixel(x, y)[0] = x < 4 ? 40 : 220;
    }
  }
  const auto bytes = [](const QImage& image) {
    return QByteArray(reinterpret_cast<const char*>(image.constBits()), static_cast<qsizetype>(image.sizeInBytes()));
  };
  const auto gray_bytes = [](const patchy::PixelBuffer& pixels) {
    return QByteArray(reinterpret_cast<const char*>(pixels.data().data()), static_cast<qsizetype>(pixels.data().size()));
  };

  const auto doubled = QTransform::fromScale(2.0, 2.0);
  const auto bicubic = patchy::ui::resample_transformed_rgba8(source, doubled, Interpolation::Bicubic);
  const auto smoother = patchy::ui::resample_transformed_rgba8(source, doubled, Interpolation::BicubicSmoother);
  const auto sharper = patchy::ui::resample_transformed_rgba8(source, doubled, Interpolation::BicubicSharper);
  const auto automatic = patchy::ui::resample_transformed_rgba8(source, doubled, Interpolation::Automatic);
  CHECK(bicubic.bounds.width == 16 && smoother.bounds.width == 16 && sharper.bounds.width == 16);
  CHECK(bytes(bicubic.image) != bytes(smoother.image));
  CHECK(bytes(bicubic.image) != bytes(sharper.image));
  CHECK(bytes(smoother.image) != bytes(sharper.image));
  CHECK(bytes(automatic.image) == bytes(smoother.image));
  // Away from the step and the image border (whose outside taps read transparent)
  // every kernel keeps the flat values: the (B, C) weights sum to 1. Output column
  // 4 samples source x 1.75 (taps 0..3), column 11 samples 5.25 (taps 4..7).
  for (const auto* result : {&bicubic, &smoother, &sharper}) {
    const auto* row = result->image.constScanLine(8);
    CHECK(row[4 * 4] == 40 && row[4 * 4 + 3] == 255);
    CHECK(row[11 * 4] == 220 && row[11 * 4 + 3] == 255);
  }

  const auto halved = QTransform::fromScale(0.5, 0.5);
  CHECK(bytes(patchy::ui::resample_transformed_rgba8(source, halved, Interpolation::Automatic).image) ==
        bytes(patchy::ui::resample_transformed_rgba8(source, halved, Interpolation::BicubicSharper).image));
  CHECK(bytes(patchy::ui::resample_transformed_rgba8(source, QTransform(), Interpolation::Automatic).image) ==
        bytes(patchy::ui::resample_transformed_rgba8(source, QTransform(), Interpolation::Bicubic).image));

  const auto gray_smoother = patchy::ui::resample_transformed_gray8(gray, 0, doubled, Interpolation::BicubicSmoother);
  const auto gray_sharper = patchy::ui::resample_transformed_gray8(gray, 0, doubled, Interpolation::BicubicSharper);
  const auto gray_automatic = patchy::ui::resample_transformed_gray8(gray, 0, doubled, Interpolation::Automatic);
  CHECK(gray_bytes(gray_smoother.pixels) != gray_bytes(gray_sharper.pixels));
  CHECK(gray_bytes(gray_automatic.pixels) == gray_bytes(gray_smoother.pixels));
  CHECK(gray_bytes(patchy::ui::resample_transformed_gray8(gray, 0, halved, Interpolation::Automatic).pixels) ==
        gray_bytes(patchy::ui::resample_transformed_gray8(gray, 0, halved, Interpolation::BicubicSharper).pixels));
}

}  // namespace

std::vector<patchy::test::TestCase> group_transform_tests() {
  return {
      {"gray8_resample_identity_and_default_fill", gray8_resample_identity_and_default_fill},
      {"transform_resample_cubic_variants_and_automatic", transform_resample_cubic_variants_and_automatic},
      {"ui_group_free_transform_scales_folder_members_together",
       ui_group_free_transform_scales_folder_members_together},
      {"ui_multi_select_free_transform_transforms_selection_together",
       ui_multi_select_free_transform_transforms_selection_together},
      {"ui_group_transform_resamples_linked_masks", ui_group_transform_resamples_linked_masks},
      {"ui_group_transform_carries_the_folders_own_masks", ui_group_transform_carries_the_folders_own_masks},
      {"ui_free_transform_single_layer_rotates_linked_mask", ui_free_transform_single_layer_rotates_linked_mask},
      {"ui_group_transform_commit_deferred_refresh_never_shows_old_geometry",
       ui_group_transform_commit_deferred_refresh_never_shows_old_geometry},
      {"ui_group_transform_refuses_locked_and_unparsed_members",
       ui_group_transform_refuses_locked_and_unparsed_members},
      {"ui_group_transform_session_disables_warp_and_esc_cancels",
       ui_group_transform_session_disables_warp_and_esc_cancels},
      {"ui_group_transform_selection_reemission_keeps_session",
       ui_group_transform_selection_reemission_keeps_session},
      {"ui_move_passive_transform_controls_frame_folder_and_multi_selection",
       ui_move_passive_transform_controls_frame_folder_and_multi_selection},
      {"ui_move_double_click_commits_free_transform_inside_box",
       ui_move_double_click_commits_free_transform_inside_box},
      {"ui_move_nudge_refreshes_stationary_hover_outline", ui_move_nudge_refreshes_stationary_hover_outline},
      {"ui_linked_layers_move_nudge_drag_and_free_transform_together",
       ui_linked_layers_move_nudge_drag_and_free_transform_together},
      {"ui_layer_and_free_transform_nudges_accept_keypad_modifier",
       ui_layer_and_free_transform_nudges_accept_keypad_modifier},
      {"ui_move_held_arrow_nudges_layer_as_one_undo_step", ui_move_held_arrow_nudges_layer_as_one_undo_step},
      {"ui_move_held_arrow_nudges_linked_layers_as_one_undo_step",
       ui_move_held_arrow_nudges_linked_layers_as_one_undo_step},
      {"ui_pinball_folder_free_transform_end_to_end", ui_pinball_folder_free_transform_end_to_end},
      {"ui_select_all_free_transform_transforms_retronight_poster",
       ui_select_all_free_transform_transforms_retronight_poster},
      {"ui_group_transform_folder_with_stroke_only_shape_layers_if_available",
       ui_group_transform_folder_with_stroke_only_shape_layers_if_available},
  };
}
