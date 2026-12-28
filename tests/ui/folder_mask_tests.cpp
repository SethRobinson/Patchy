// A folder's own masks move with it (GitHub issue 889): Move tool drags, arrow nudges, Align,
// the Properties X/Y fields, Alt-drag copies, a folder in a folder, linked and unlinked raster
// and vector masks, one undo step, and a live drag that shows what the release commits.
#include "core/adjustment_layer.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "core/layer_tree.hpp"
#include "core/pixel_buffer.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include <QApplication>
#include <QColor>
#include <QImage>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointF>
#include <QString>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

constexpr patchy::Rect kCanvas{0, 0, 240, 160};

patchy::LayerMask filled_mask(patchy::Rect bounds, std::uint8_t value, std::uint8_t default_color) {
  patchy::PixelBuffer pixels(bounds.width, bounds.height, patchy::PixelFormat::gray8());
  pixels.clear(value);
  return patchy::LayerMask{bounds, std::move(pixels), default_color, false};
}

patchy::LayerVectorMask rectangle_vector_mask(patchy::Rect bounds) {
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

patchy::Layer solid_leaf(patchy::Document& document, const char* name, patchy::Rect bounds, QColor color) {
  patchy::Layer layer(document.allocate_layer_id(), name,
                      solid_pixels(bounds.width, bounds.height, patchy::PixelFormat::rgba8(), color));
  layer.set_bounds(bounds);
  return layer;
}

struct FolderScene {
  patchy::Document document{kCanvas.width, kCanvas.height, patchy::PixelFormat::rgba8()};
  patchy::LayerId outer{0};
  patchy::LayerId inner{0};
  patchy::LayerId red{0};
  patchy::LayerId blue{0};
};

// Paper under a folder "Outer" (raster mask 30,20 80x70, black outside) that holds "Red" (own
// linked mask) and a folder "Inner" (raster mask hiding a 24x20 hole, white outside) with "Blue".
FolderScene folder_scene() {
  FolderScene scene;
  auto& document = scene.document;
  document.add_pixel_layer("Paper", solid_pixels(kCanvas.width, kCanvas.height, patchy::PixelFormat::rgba8(),
                                                 QColor(Qt::white)));
  patchy::Layer outer(document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  scene.outer = outer.id();
  outer.set_mask(filled_mask(patchy::Rect{30, 20, 80, 70}, 255, 0));
  auto red = solid_leaf(document, "Red", patchy::Rect{20, 14, 60, 80}, QColor(230, 30, 30));
  scene.red = red.id();
  red.set_mask(filled_mask(patchy::Rect{24, 26, 50, 58}, 255, 0));
  outer.add_child(std::move(red));
  patchy::Layer inner(document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  scene.inner = inner.id();
  inner.set_mask(filled_mask(patchy::Rect{84, 40, 24, 20}, 0, 255));
  auto blue = solid_leaf(document, "Blue", patchy::Rect{70, 28, 60, 48}, QColor(20, 90, 240));
  scene.blue = blue.id();
  inner.add_child(std::move(blue));
  outer.add_child(std::move(inner));
  document.add_layer(std::move(outer));
  return scene;
}

void select_rows(QListWidget& list, const std::vector<patchy::LayerId>& ids) {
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

void drag(patchy::ui::CanvasWidget& canvas, QPoint from_document, QPoint delta,
          Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  const auto from = canvas.widget_position_for_document_point(from_document);
  const auto to = canvas.widget_position_for_document_point(from_document + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, modifiers);
  send_mouse(canvas, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton, modifiers);
  send_mouse(canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, modifiers);
  send_mouse(canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, modifiers);
  QApplication::processEvents();
}

QPoint mask_origin(const patchy::Document& document, patchy::LayerId id) {
  const auto* layer = document.find_layer(id);
  CHECK(layer != nullptr && layer->mask().has_value());
  return layer != nullptr && layer->mask().has_value() ? QPoint(layer->mask()->bounds.x, layer->mask()->bounds.y)
                                                        : QPoint(-9999, -9999);
}

QPoint layer_origin(const patchy::Document& document, patchy::LayerId id) {
  const auto* layer = document.find_layer(id);
  CHECK(layer != nullptr);
  return layer != nullptr ? QPoint(layer->bounds().x, layer->bounds().y) : QPoint(-9999, -9999);
}

struct MoveWindow {
  explicit MoveWindow(patchy::Document document) {
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Folder Masks"));
    canvas = require_canvas(window);
    layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    canvas->set_auto_select_layer(false);
    canvas->set_show_transform_controls(false);
    canvas->set_snap_enabled(false);
    canvas->setFocus();
    QApplication::processEvents();
  }
  [[nodiscard]] patchy::Document& document() { return patchy::ui::MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Document& view() { return document(); }
  void select(const std::vector<patchy::LayerId>& ids) {
    select_rows(*layer_list, ids);
    canvas->setFocus();
  }
  void undo() {
    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
  }
  [[nodiscard]] std::size_t undo_depth() {
    return patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  }

  patchy::ui::MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};
  QListWidget* layer_list{nullptr};
};

// Selected folder: a nudge, a drag, an alignment and a typed position each move its mask, the
// nested folder's mask and the layers' masks by the same delta, in one undo step.
void ui_move_folder_carries_its_linked_masks() {
  auto scene = folder_scene();
  const auto ids = std::pair{scene.outer, scene.inner};
  const auto red = scene.red;
  const auto blue = scene.blue;
  MoveWindow move(std::move(scene.document));
  const auto expect_at = [&](QPoint delta) {
    CHECK(layer_origin(move.view(), red) == QPoint(20, 14) + delta);
    CHECK(mask_origin(move.view(), red) == QPoint(24, 26) + delta);
    CHECK(layer_origin(move.view(), blue) == QPoint(70, 28) + delta);
    CHECK(mask_origin(move.view(), ids.first) == QPoint(30, 20) + delta);
    CHECK(mask_origin(move.view(), ids.second) == QPoint(84, 40) + delta);
  };
  const auto expect_one_step = [&](QPoint delta, auto&& run) {
    const auto before = patchy::ui::qimage_from_document(move.view(), true);
    const auto depth = move.undo_depth();
    run();
    expect_at(delta);
    CHECK(move.undo_depth() == depth + 1);
    move.undo();
    expect_at(QPoint(0, 0));
    CHECK(images_equal_rgba(before, patchy::ui::qimage_from_document(move.view(), true)));
  };
  move.select({ids.first});
  expect_one_step(QPoint(1, 0), [&] { send_key(*move.canvas, Qt::Key_Right); });
  expect_one_step(QPoint(36, 22), [&] { drag(*move.canvas, QPoint(180, 120), QPoint(36, 22)); });
  // Drags off the canvas and past its other side keep the masks whole.
  expect_one_step(QPoint(-70, -40), [&] { drag(*move.canvas, QPoint(180, 120), QPoint(-70, -40)); });
  expect_one_step(QPoint(-20, 0), [&] {
    require_hotkey_action(move.window, QStringLiteral("layer.align_left"))->trigger();
    QApplication::processEvents();
  });
  const auto frame = move.canvas->layer_frame_state();
  CHECK(frame.has_value() && frame->editable);
  if (frame.has_value()) {
    expect_one_step(QPoint(13, 7), [&] { CHECK(move.canvas->set_layer_frame(frame->rect.translated(13, 7))); });
  }
}

// An unlinked folder mask stays where it is, raster and vector, while the folder's layers move.
void ui_move_folder_leaves_its_unlinked_masks() {
  auto scene = folder_scene();
  auto* outer = scene.document.find_layer(scene.outer);
  auto* inner = scene.document.find_layer(scene.inner);
  patchy::set_layer_mask_linked(*outer, false);
  auto vector = rectangle_vector_mask(patchy::Rect{26, 18, 90, 60});
  vector.unlinked = true;
  const auto vector_path = vector.path;
  inner->set_vector_mask(std::move(vector));
  patchy::update_vector_mask_raster(*inner, kCanvas);
  const auto outer_id = scene.outer;
  const auto inner_id = scene.inner;
  const auto red = scene.red;
  MoveWindow move(std::move(scene.document));
  move.select({outer_id});
  drag(*move.canvas, QPoint(180, 120), QPoint(25, 10));
  send_key(*move.canvas, Qt::Key_Down);
  QApplication::processEvents();
  CHECK(layer_origin(move.view(), red) == QPoint(45, 25));
  CHECK(mask_origin(move.view(), outer_id) == QPoint(30, 20));
  CHECK(mask_origin(move.view(), inner_id) == QPoint(109, 51));  // the nested folder's raster mask is linked
  CHECK(move.view().find_layer(inner_id)->vector_mask()->path == vector_path);
}

// Moving only what is inside a folder leaves the folder's mask alone, whether one layer or all of
// them are selected; moving the nested folder takes its own mask but not the parent's.
void ui_move_folder_children_leave_the_parents_mask() {
  auto scene = folder_scene();
  const auto outer = scene.outer;
  const auto inner = scene.inner;
  const auto red = scene.red;
  const auto blue = scene.blue;
  MoveWindow move(std::move(scene.document));
  move.select({red});
  drag(*move.canvas, QPoint(180, 120), QPoint(12, 9));
  CHECK(layer_origin(move.view(), red) == QPoint(32, 23));
  CHECK(mask_origin(move.view(), outer) == QPoint(30, 20));
  CHECK(mask_origin(move.view(), inner) == QPoint(84, 40));
  move.select({red, blue});
  send_key(*move.canvas, Qt::Key_Down, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(layer_origin(move.view(), red) == QPoint(32, 33) && layer_origin(move.view(), blue) == QPoint(70, 38));
  CHECK(mask_origin(move.view(), outer) == QPoint(30, 20));
  CHECK(mask_origin(move.view(), inner) == QPoint(84, 40));
  move.select({inner});
  drag(*move.canvas, QPoint(180, 120), QPoint(-15, 6));
  CHECK(layer_origin(move.view(), blue) == QPoint(55, 44));
  CHECK(mask_origin(move.view(), inner) == QPoint(69, 46));
  CHECK(mask_origin(move.view(), outer) == QPoint(30, 20));
  CHECK(layer_origin(move.view(), red) == QPoint(32, 33));
}

// The folder's linked vector mask: path and drawn coverage move together, with an inverted one's
// coverage still filling the canvas.
void ui_move_folder_carries_its_vector_mask() {
  for (const bool inverted : {false, true}) {
    auto scene = folder_scene();
    auto* outer = scene.document.find_layer(scene.outer);
    auto vector = rectangle_vector_mask(patchy::Rect{36, 24, 60, 44});
    vector.inverted = inverted;
    outer->set_vector_mask(std::move(vector));
    patchy::update_vector_mask_raster(*outer, kCanvas);
    const auto outer_id = scene.outer;
    MoveWindow move(std::move(scene.document));
    move.select({outer_id});
    drag(*move.canvas, QPoint(180, 120), QPoint(30, 18));
    const auto* moved = move.view().find_layer(outer_id);
    CHECK(moved != nullptr && moved->vector_mask() != nullptr);
    if (moved == nullptr || moved->vector_mask() == nullptr) {
      return;
    }
    auto expected = *moved;
    auto fresh = rectangle_vector_mask(patchy::Rect{66, 42, 60, 44});
    fresh.inverted = inverted;
    CHECK(moved->vector_mask()->path == fresh.path);
    expected.set_vector_mask(std::move(fresh));
    patchy::update_vector_mask_raster(expected, kCanvas);
    int wrong = 0;
    for (int y = 0; y < kCanvas.height; ++y) {
      for (int x = 0; x < kCanvas.width; ++x) {
        wrong += patchy::vector_mask_alpha_at(*moved, x, y) == patchy::vector_mask_alpha_at(expected, x, y) ? 0 : 1;
      }
    }
    CHECK(wrong == 0);
  }
}

// Alt-drag: the copy's masks land with the copy, the original's stay.
void ui_move_folder_alt_drag_copy_carries_its_masks() {
  auto scene = folder_scene();
  const auto outer = scene.outer;
  const auto inner = scene.inner;
  MoveWindow move(std::move(scene.document));
  move.select({outer});
  const auto count = move.view().layers().size();
  drag(*move.canvas, QPoint(60, 50), QPoint(40, 30), Qt::AltModifier);
  CHECK(move.view().layers().size() == count + 1);
  CHECK(mask_origin(move.view(), outer) == QPoint(30, 20));
  CHECK(mask_origin(move.view(), inner) == QPoint(84, 40));
  const auto& copy = move.view().layers().back();
  CHECK(copy.id() != outer && copy.children().size() == 2);
  if (copy.children().size() == 2) {
    CHECK(mask_origin(move.view(), copy.id()) == QPoint(70, 50));
    CHECK(mask_origin(move.view(), copy.children()[1].id()) == QPoint(124, 70));
  }
}

// A folder locked in position inside the moved one keeps its mask with its layers.
void ui_move_folder_keeps_a_locked_folders_mask() {
  auto scene = folder_scene();
  patchy::set_layer_locks_position(*scene.document.find_layer(scene.inner), true);
  const auto outer = scene.outer;
  const auto inner = scene.inner;
  const auto blue = scene.blue;
  MoveWindow move(std::move(scene.document));
  move.select({outer});
  drag(*move.canvas, QPoint(180, 120), QPoint(12, 8));
  CHECK(mask_origin(move.view(), outer) == QPoint(42, 28));
  CHECK(mask_origin(move.view(), inner) == QPoint(84, 40));
  CHECK(layer_origin(move.view(), blue) == QPoint(70, 28));
}

// Saved after a move, the folder's mask opens where it was put.
void ui_move_folder_mask_survives_psd_round_trip() {
  auto scene = folder_scene();
  const auto outer = scene.outer;
  MoveWindow move(std::move(scene.document));
  move.select({outer});
  drag(*move.canvas, QPoint(180, 120), QPoint(36, 22));
  require_action(move.window, "imageRotate180Action")->trigger();
  QApplication::processEvents();
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(move.view());
  const auto reopened = patchy::psd::DocumentIo::read(bytes);
  const patchy::Layer* folder = nullptr;
  for (const auto& layer : reopened.layers()) {
    folder = layer.name() == "Outer" ? &layer : folder;
  }
  CHECK(folder != nullptr && folder->mask().has_value());
  if (folder != nullptr && folder->mask().has_value()) {
    CHECK((folder->mask()->bounds == patchy::Rect{240 - 66 - 80, 160 - 42 - 70, 80, 70}));
    CHECK(folder->mask()->default_color == 0);
  }
  CHECK(images_equal_rgba(patchy::ui::qimage_from_document(move.view(), true),
                          patchy::ui::qimage_from_document(reopened, true)));
}

// What the drag shows before the release is what the release commits.
struct PreviewCase {
  const char* name;
  std::function<void(FolderScene&)> prepare;
  QPoint delta;
  // The moving set and everything over it are one flat snapshot in a proxy drag, so content the
  // folder's mask uncovers without moving is only shown by live frames.
  bool proxy_exact{true};
};

int preview_mismatches(const PreviewCase& test_case, double zoom, bool proxy, int drags) {
  EnvironmentVariableRestorer restore_latch("PATCHY_MOVE_LIVE_LATCH_MS");
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", proxy ? QByteArray("0") : QByteArray("100000"));
  auto scene = folder_scene();
  test_case.prepare(scene);
  patchy::ui::CanvasWidget canvas;
  canvas.resize(620, 460);
  canvas.set_document(&scene.document);
  canvas.set_zoom(zoom);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({scene.outer});
  canvas.show();
  QApplication::processEvents();
  int total = 0;
  for (int index = 0; index < drags; ++index) {
    const auto stats = canvas.render_cache_diagnostics();
    // A second drag goes back part of the way, over the caches the first one kept.
    const auto delta = index == 0 ? test_case.delta : -test_case.delta / 2;
    const auto start = canvas.widget_position_for_document_point(QPoint(120, 130));
    const auto end = canvas.widget_position_for_document_point(QPoint(120, 130) + delta);
    send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, start + (end - start) / 2, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    const auto dragging = canvas.grab().toImage();
    const auto readout = canvas.drag_readout_widget_rect().adjusted(-3, -3, 3, 3);
    const auto mid_stats = canvas.render_cache_diagnostics();
    if (proxy) {
      CHECK(mid_stats.move_proxy_previews > stats.move_proxy_previews);
    } else {
      CHECK(mid_stats.move_proxy_previews == stats.move_proxy_previews);
    }
    CHECK(mid_stats.move_outline_previews == stats.move_outline_previews);
    send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!canvas.render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas.render_settled());
    const auto released = canvas.grab().toImage();
    // And the release itself against a canvas that never saw the drag.
    canvas.force_refresh();
    QApplication::processEvents();
    const auto settled = canvas.grab().toImage();
    const auto origin = canvas.widget_position_for_document_point(QPoint(0, 0));
    const auto corner = canvas.widget_position_for_document_point(QPoint(kCanvas.width, kCanvas.height));
    const QRect area = QRect(origin, corner).adjusted(4, 4, -4, -4).intersected(settled.rect());
    // The drag draws a dashed outline around every layer it moves.
    std::vector<QRect> outlines;
    const std::function<void(const patchy::Layer&)> add_outlines = [&](const patchy::Layer& layer) {
      if (layer.kind() == patchy::LayerKind::Pixel) {
        const auto bounds = layer.bounds();
        outlines.push_back(QRect(canvas.widget_position_for_document_point(QPoint(bounds.x, bounds.y)),
                                 canvas.widget_position_for_document_point(
                                     QPoint(bounds.x + bounds.width, bounds.y + bounds.height))));
      }
      for (const auto& child : layer.children()) {
        add_outlines(child);
      }
    };
    add_outlines(*std::as_const(scene.document).find_layer(scene.outer));
    const auto on_outline = [&outlines](QPoint point) {
      return std::any_of(outlines.begin(), outlines.end(), [point](const QRect& rect) {
        return rect.adjusted(-3, -3, 3, 3).contains(point) && !rect.adjusted(3, 3, -3, -3).contains(point);
      });
    };
    int samples = 0;
    int colored = 0;
    int live_wrong = 0;
    int release_wrong = 0;
    std::optional<QPoint> first_wrong;
    for (int y = area.top(); y <= area.bottom(); y += 2) {
      for (int x = area.left(); x <= area.right(); x += 2) {
        const auto pixel = settled.pixelColor(x, y);
        // Away from edges only: the reduced-size live frame rounds them differently.
        bool flat = true;
        for (const auto& offset : {QPoint(-4, -4), QPoint(4, -4), QPoint(-4, 4), QPoint(4, 4), QPoint(4, 0),
                                   QPoint(-4, 0), QPoint(0, 4), QPoint(0, -4)}) {
          const QPoint near = QPoint(x, y) + offset;
          flat = flat && settled.rect().contains(near) && color_close(settled.pixelColor(near), pixel, 6);
        }
        if (!flat) {
          continue;
        }
        ++samples;
        colored += color_close(pixel, QColor(Qt::white), 6) ? 0 : 1;
        release_wrong += color_close(released.pixelColor(x, y), pixel, 6) ? 0 : 1;
        if (!readout.contains(x, y) && !on_outline(QPoint(x, y)) &&
            !color_close(dragging.pixelColor(x, y), pixel, 12)) {
          ++live_wrong;
          if (!first_wrong.has_value()) {
            first_wrong = (QPointF(QPoint(x, y) - origin) / zoom).toPoint();
          }
        }
      }
    }
    // Enough of the moved picture to compare; at half size little of it is away from an edge.
    const bool compared = samples > 400 && colored > (zoom < 1.0 ? 2 : 40);
    if (!compared) {
      std::cout << "  " << test_case.name << " at zoom " << zoom << ", drag " << index + 1 << ": only " << colored
                << " colored of " << samples << " samples\n";
    }
    CHECK(compared);
    if (live_wrong + release_wrong != 0) {
      std::cout << "  " << test_case.name << " at zoom " << zoom << (proxy ? " (proxy)" : " (live)") << ", drag "
                << index + 1 << ": " << live_wrong << " live and " << release_wrong << " released of " << samples
                << " samples differ";
      if (first_wrong.has_value()) {
        std::cout << ", first at document " << first_wrong->x() << ',' << first_wrong->y();
      }
      std::cout << '\n';
      const auto artifact = std::string("ui_folder_mask_preview_") + test_case.name;
      dragging.save(QString::fromStdString("test-artifacts/" + artifact + "_drag.png"));
      settled.save(QString::fromStdString("test-artifacts/" + artifact + "_settled.png"));
    }
    total += live_wrong + release_wrong;
  }
  return total;
}

void ui_move_folder_mask_drag_shows_what_release_commits() {
  const std::vector<PreviewCase> cases{
      {"linked", [](FolderScene&) {}, QPoint(44, 30)},
      {"linked_off_canvas", [](FolderScene&) {}, QPoint(-48, -30)},
      {"outer_unlinked",
       [](FolderScene& scene) { patchy::set_layer_mask_linked(*scene.document.find_layer(scene.outer), false); },
       QPoint(44, 30), false},
      {"vector",
       [](FolderScene& scene) {
         auto* outer = scene.document.find_layer(scene.outer);
         outer->mask().reset();
         outer->set_vector_mask(rectangle_vector_mask(patchy::Rect{36, 24, 60, 44}));
         patchy::update_vector_mask_raster(*outer, kCanvas);
       },
       QPoint(44, 30)},
      {"vector_inverted",
       [](FolderScene& scene) {
         auto* outer = scene.document.find_layer(scene.outer);
         outer->mask().reset();
         auto mask = rectangle_vector_mask(patchy::Rect{36, 24, 30, 44});
         mask.inverted = true;
         outer->set_vector_mask(std::move(mask));
         patchy::update_vector_mask_raster(*outer, kCanvas);
       },
       QPoint(44, 30)},
      {"layer_vector_mask",
       [](FolderScene& scene) {
         auto* red = scene.document.find_layer(scene.red);
         red->mask().reset();
         red->set_vector_mask(rectangle_vector_mask(patchy::Rect{30, 26, 34, 40}));
         patchy::update_vector_mask_raster(*red, kCanvas);
       },
       QPoint(44, 30)},
      // The mask moves over content that stays: a locked layer inside the folder.
      {"locked_child",
       [](FolderScene& scene) {
         auto still = solid_leaf(scene.document, "Still", patchy::Rect{10, 10, 200, 140}, QColor(240, 200, 40));
         patchy::set_layer_locks_position(still, true);
         auto* outer = scene.document.find_layer(scene.outer);
         outer->children().insert(outer->children().begin(), std::move(still));
       },
       QPoint(44, 30), false},
      {"adjustment_inside",
       [](FolderScene& scene) {
         patchy::AdjustmentSettings warm;
         warm.kind = patchy::AdjustmentKind::ColorBalance;
         warm.color_balance = patchy::ColorBalanceAdjustment{-90, 0, 40};
         patchy::Layer adjustment(scene.document.allocate_layer_id(), "Cool", patchy::LayerKind::Adjustment);
         patchy::configure_adjustment_layer(adjustment, warm);
         adjustment.set_bounds(kCanvas);
         adjustment.set_mask(filled_mask(patchy::Rect{36, 26, 40, 40}, 255, 0));
         scene.document.find_layer(scene.outer)->add_child(std::move(adjustment));
       },
       QPoint(44, 30), false},
      {"styled_folder",
       [](FolderScene& scene) {
         auto* outer = scene.document.find_layer(scene.outer);
         patchy::LayerColorOverlay overlay;
         overlay.enabled = true;
         overlay.color = patchy::RgbColor{60, 200, 90};
         overlay.opacity = 0.5F;
         outer->layer_style().color_overlays.push_back(overlay);
       },
       QPoint(44, 30)},
  };
  int total = 0;
  for (const auto& test_case : cases) {
    for (const auto zoom : {2.0, 0.5}) {
      total += preview_mismatches(test_case, zoom, false, 2);
      if (test_case.proxy_exact) {
        total += preview_mismatches(test_case, zoom, true, 2);
      }
    }
  }
  CHECK(total == 0);
}

}  // namespace

std::vector<patchy::test::TestCase> folder_mask_tests() {
  return {
      {"ui_move_folder_carries_its_linked_masks", ui_move_folder_carries_its_linked_masks},
      {"ui_move_folder_leaves_its_unlinked_masks", ui_move_folder_leaves_its_unlinked_masks},
      {"ui_move_folder_children_leave_the_parents_mask", ui_move_folder_children_leave_the_parents_mask},
      {"ui_move_folder_carries_its_vector_mask", ui_move_folder_carries_its_vector_mask},
      {"ui_move_folder_alt_drag_copy_carries_its_masks", ui_move_folder_alt_drag_copy_carries_its_masks},
      {"ui_move_folder_keeps_a_locked_folders_mask", ui_move_folder_keeps_a_locked_folders_mask},
      {"ui_move_folder_mask_survives_psd_round_trip", ui_move_folder_mask_survives_psd_round_trip},
      {"ui_move_folder_mask_drag_shows_what_release_commits", ui_move_folder_mask_drag_shows_what_release_commits},
  };
}
