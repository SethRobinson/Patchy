// A picture into a layer mask (GitHub issue 893, docs/layer-mask-fill.md): Edit > Paste with a
// layer mask selected, and a layer dropped on another layer's mask thumbnail.
#include "core/adjustment_layer.hpp"
#include "core/document_depth.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_depth.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_geometry.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QImage>
#include <QLinearGradient>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QScopeGuard>
#include <QStatusBar>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using Access = patchy::ui::MainWindowTestAccess;
using patchy::ui::CanvasWidget;

constexpr int kWidth = 96;
constexpr int kHeight = 72;
// "Map" lies at (12, 8), 40 x 32, in four 10 px bands: white, middle gray, black, transparent.
constexpr QRect kMapRect(12, 8, 40, 32);
constexpr int kWhiteX = 16;
constexpr int kGrayX = 26;
constexpr int kBlackX = 36;
constexpr int kClearX = 46;
constexpr int kMapY = 20;

patchy::PixelBuffer map_pixels() {
  auto pixels = solid_pixels(kMapRect.width(), kMapRect.height(), patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 10, kMapRect.height()), QColor(255, 255, 255));
  fill_pixel_rect(pixels, QRect(10, 0, 10, kMapRect.height()), QColor(128, 128, 128));
  fill_pixel_rect(pixels, QRect(20, 0, 10, kMapRect.height()), QColor(0, 0, 0));
  return pixels;
}

patchy::LayerMask white_mask(int width, int height) {
  patchy::LayerMask mask;
  mask.bounds = patchy::Rect::from_size(width, height);
  mask.pixels = patchy::PixelBuffer(width, height, patchy::PixelFormat::gray8());
  mask.pixels.clear(255);
  mask.default_color = 255;
  return mask;
}

// Selection strength per pixel, nothing selected outside the rects.
patchy::PixelBuffer selection_coverage(const std::vector<std::pair<QRect, int>>& parts) {
  patchy::PixelBuffer coverage(kWidth, kHeight, patchy::PixelFormat::gray8());
  coverage.clear(0);
  for (const auto& [rect, value] : parts) {
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
      for (int x = rect.left(); x <= rect.right(); ++x) {
        coverage.pixel(x, y)[0] = static_cast<std::uint8_t>(value);
      }
    }
  }
  return coverage;
}

// Bottom to top: white "Background", red "Picture" with a white mask, "Map".
patchy::Document mask_fill_document() {
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(255, 255, 255)));
  patchy::Layer picture(document.allocate_layer_id(), "Picture",
                        solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(220, 30, 30)));
  picture.set_mask(white_mask(kWidth, kHeight));
  document.add_layer(std::move(picture));
  patchy::Layer map(document.allocate_layer_id(), "Map", map_pixels());
  map.set_bounds(patchy::ui::to_core_rect(kMapRect));
  document.add_layer(std::move(map));
  document.set_active_layer(document.layers().back().id());
  return document;
}

const patchy::Layer* find_named(const std::vector<patchy::Layer>& layers, std::string_view name) {
  for (const auto& layer : layers) {
    if (layer.name() == name) {
      return &layer;
    }
    if (const auto* child = find_named(layer.children(), name); child != nullptr) {
      return child;
    }
  }
  return nullptr;
}

struct MaskFillWindow {
  patchy::ui::MainWindow window;
  CanvasWidget* canvas{nullptr};
  QListWidget* list{nullptr};

  explicit MaskFillWindow(patchy::Document source) {
    QApplication::clipboard()->clear();
    window.add_document_session(std::move(source), QStringLiteral("Mask fill"));
    show_window(window);
    canvas = require_canvas(window);
    canvas->fit_to_view();
    list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(list != nullptr);
    QApplication::processEvents();
  }
  ~MaskFillWindow() { QApplication::clipboard()->clear(); }
  MaskFillWindow(const MaskFillWindow&) = delete;
  MaskFillWindow& operator=(const MaskFillWindow&) = delete;

  [[nodiscard]] const patchy::Document& document() { return std::as_const(Access::document(window)); }
  [[nodiscard]] const patchy::Layer& layer(std::string_view name) {
    const auto* found = find_named(document().layers(), name);
    CHECK(found != nullptr);
    return *found;
  }
  [[nodiscard]] std::vector<std::string> order() {
    std::vector<std::string> names;
    for (const auto& layer : document().layers()) {
      names.push_back(layer.name());
    }
    return names;
  }
  [[nodiscard]] std::ptrdiff_t undo_depth() { return Access::undo_depth_for_canvas(window, canvas); }
  [[nodiscard]] QString status() { return window.statusBar()->currentMessage(); }

  // Mask value 0..255 at a document position, outside the mask's bounds included.
  [[nodiscard]] double mask(std::string_view name, int x, int y) {
    const auto& mask = layer(name).mask();
    CHECK(mask.has_value());
    if (!mask->bounds.contains(x, y)) {
      return mask->default_color;
    }
    return patchy::coverage_at(mask->pixels, x - mask->bounds.x, y - mask->bounds.y) * 255.0;
  }

  void trigger(const char* action) {
    require_action(window, action)->trigger();
    QApplication::processEvents();
  }
  void copy_layer(const QString& name) {
    click_layer_row_thumbnail(*list, name, QStringLiteral("layerContentThumbnail"));
    trigger("editCopyAction");
  }
  void select_mask(const QString& name) {
    click_layer_row_thumbnail(*list, name, QStringLiteral("layerMaskThumbnail"));
    CHECK(canvas->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask);
  }

  // Viewport positions in the Layers panel.
  [[nodiscard]] QRect mask_thumbnail(const QString& name) {
    auto* row = list->itemWidget(require_layer_item(*list, name));
    CHECK(row != nullptr);
    auto* thumbnail = row->findChild<QWidget*>(QStringLiteral("layerMaskThumbnail"));
    CHECK(thumbnail != nullptr);
    return QRect(thumbnail->mapTo(list->viewport(), QPoint(0, 0)), thumbnail->size());
  }
  [[nodiscard]] QPoint row_top(const QString& name) {
    const auto rect = list->visualItemRect(require_layer_item(*list, name));
    return QPoint(rect.right() - 40, rect.top() + 2);
  }
  bool drop(const std::vector<patchy::LayerId>& ids, QPoint position,
            Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    bool entered = false;
    send_layer_drop_to_widget(*list->viewport(), position, ids, Access::session_id_for_canvas(window, canvas),
                              modifiers, &entered);
    return entered;
  }
};

// A drag held over the Layers panel, for what it shows before the drop.
class HeldLayerDrag {
public:
  HeldLayerDrag(MaskFillWindow& scene, const std::vector<patchy::LayerId>& ids, QPoint position,
                Qt::KeyboardModifiers modifiers = Qt::NoModifier)
      : list_(*scene.list), modifiers_(modifiers) {
    mime_.setData(QString::fromLatin1(patchy::ui::kLayerDragMimeType), patchy::ui::layer_ids_to_mime_data(ids));
    mime_.setData(QString::fromLatin1(patchy::ui::kLayerDragSourceSessionMimeType),
                  patchy::ui::layer_drag_source_session_to_mime_data(
                      Access::session_id_for_canvas(scene.window, scene.canvas)));
    QDragEnterEvent enter(drag_event_position(position), kActions, &mime_, Qt::LeftButton, modifiers_);
    QApplication::sendEvent(list_.viewport(), &enter);
    CHECK(enter.isAccepted());
    move(position);
  }
  void move(QPoint position) {
    QDragMoveEvent event(drag_event_position(position), kActions, &mime_, Qt::LeftButton, modifiers_);
    QApplication::sendEvent(list_.viewport(), &event);
    CHECK(event.isAccepted());
    action_ = event.dropAction();
    QApplication::processEvents();
  }
  void leave() {
    QDragLeaveEvent event;
    QApplication::sendEvent(list_.viewport(), &event);
    QApplication::processEvents();
  }
  [[nodiscard]] Qt::DropAction action() const { return action_; }
  [[nodiscard]] bool shows(const char* indicator) const {
    const auto* widget = list_.findChild<QWidget*>(QString::fromLatin1(indicator));
    return widget != nullptr && widget->isVisible();
  }
  [[nodiscard]] bool highlights_mask() const { return shows("layerDropMaskHighlightIndicator"); }

private:
  static constexpr Qt::DropActions kActions = Qt::CopyAction | Qt::MoveAction;
  QListWidget& list_;
  Qt::KeyboardModifiers modifiers_;
  QMimeData mime_;
  Qt::DropAction action_{Qt::IgnoreAction};
};

// 8-bit gray read back as a float.
bool near_gray(double actual, double expected, double tolerance = 0.1) {
  return std::abs(actual - expected) <= tolerance;
}

void check_canvas(MaskFillWindow& scene, QPoint point, QColor expected) {
  const auto actual = canvas_pixel_center(*scene.canvas, point);
  if (!color_close(actual, expected, 6)) {
    std::fprintf(stderr, "  canvas at %d,%d is %s, expected %s\n", point.x(), point.y(), qPrintable(actual.name()),
                 qPrintable(expected.name()));
  }
  CHECK(color_close(actual, expected, 6));
}

void check_map_in_mask(MaskFillWindow& scene, std::string_view name) {
  CHECK(near_gray(scene.mask(name, kWhiteX, kMapY), 255.0, 0.6));
  CHECK(near_gray(scene.mask(name, kGrayX, kMapY), 128.0, 0.6));
  CHECK(scene.mask(name, kBlackX, kMapY) == 0.0);
  CHECK(scene.mask(name, kClearX, kMapY) == 0.0);
  // Around the picture everything hides.
  CHECK(scene.mask(name, 2, 2) == 0.0);
  CHECK(scene.mask(name, kWidth - 2, kHeight - 2) == 0.0);
}

void check_white_mask(MaskFillWindow& scene, std::string_view name) {
  for (const auto x : {2, kWhiteX, kGrayX, kBlackX, kClearX, kWidth - 2}) {
    CHECK(scene.mask(name, x, kMapY) == 255.0);
  }
}

const std::vector<std::string> kUnchangedOrder{"Background", "Picture", "Map"};

void ui_layer_mask_paste_fills_mask_from_copied_layer() {
  for (const bool hidden : {false, true}) {
    auto source = mask_fill_document();
    source.layers().back().set_visible(!hidden);
    MaskFillWindow scene(std::move(source));
    scene.copy_layer(QStringLiteral("Map"));
    scene.select_mask(QStringLiteral("Picture"));
    scene.trigger("editPasteAction");

    CHECK(scene.order() == kUnchangedOrder);
    check_map_in_mask(scene, "Picture");
    CHECK(scene.undo_depth() == 1);
    CHECK(scene.canvas->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask);
    CHECK(scene.document().active_layer_id() == scene.layer("Picture").id());
    CHECK(scene.status().contains(QStringLiteral("Picture")));
    // The canvas shows it (the Map layer itself covers the bands unless it is hidden).
    check_canvas(scene, QPoint(4, 60), QColor(255, 255, 255));
    if (hidden) {
      check_canvas(scene, QPoint(kWhiteX, kMapY), QColor(220, 30, 30));
      check_canvas(scene, QPoint(kBlackX, kMapY), QColor(255, 255, 255));
      const auto between = canvas_pixel_center(*scene.canvas, QPoint(kGrayX, kMapY));
      CHECK(between.green() > 120 && between.green() < 165);
    }

    Access::undo(scene.window);
    QApplication::processEvents();
    check_white_mask(scene, "Picture");
    CHECK(scene.undo_depth() == 0);
    Access::redo(scene.window);
    QApplication::processEvents();
    check_map_in_mask(scene, "Picture");
  }
}

void ui_layer_mask_paste_keeps_mask_parameters() {
  auto source = mask_fill_document();
  auto mask = white_mask(kWidth, kHeight);
  mask.disabled = true;
  mask.density = 200;
  mask.feather = 2.0;
  source.layers()[1].set_mask(std::move(mask));
  const auto linked = patchy::layer_mask_linked(source.layers()[1]);
  MaskFillWindow scene(std::move(source));
  scene.copy_layer(QStringLiteral("Map"));
  scene.select_mask(QStringLiteral("Picture"));
  scene.trigger("editPasteAction");
  check_map_in_mask(scene, "Picture");
  const auto& filled = *scene.layer("Picture").mask();
  CHECK(filled.disabled);
  CHECK(filled.density == 200);
  CHECK(filled.feather == 2.0);
  CHECK(patchy::layer_mask_linked(scene.layer("Picture")) == linked);
}

// Pixels copied through a selection go back to their place and hide everything around them.
void ui_layer_mask_paste_fills_mask_from_copied_pixels() {
  for (const auto* paste : {"editPasteAction", "editPasteInPlaceAction"}) {
    MaskFillWindow scene(mask_fill_document());
    click_layer_row_thumbnail(*scene.list, QStringLiteral("Map"), QStringLiteral("layerContentThumbnail"));
    scene.canvas->apply_grayscale_to_selection(selection_coverage({{QRect(14, 10, 26, 20), 255}}));
    scene.trigger("editCopyAction");
    scene.canvas->clear_selection();
    const auto undo_before = scene.undo_depth();
    scene.select_mask(QStringLiteral("Picture"));
    scene.trigger(paste);

    CHECK(scene.order() == kUnchangedOrder);
    CHECK(scene.undo_depth() == undo_before + 1);
    CHECK(scene.mask("Picture", 15, 12) == 255.0);
    CHECK(near_gray(scene.mask("Picture", kGrayX, 12), 128.0));
    CHECK(scene.mask("Picture", kBlackX, 12) == 0.0);
    // White in the layer, but outside the copied part.
    CHECK(scene.mask("Picture", 13, 12) == 0.0);
    CHECK(scene.mask("Picture", 15, 35) == 0.0);
    CHECK(scene.mask("Picture", 80, 60) == 0.0);
  }
}

// With a selection only the selected part of the mask changes, by the selection's strength.
void ui_layer_mask_paste_stays_inside_active_selection() {
  MaskFillWindow scene(mask_fill_document());
  scene.copy_layer(QStringLiteral("Map"));
  scene.select_mask(QStringLiteral("Picture"));
  scene.canvas->apply_grayscale_to_selection(
      selection_coverage({{QRect(20, 10, 30, 12), 255}, {QRect(20, 22, 30, 8), 128}}));
  const auto undo_before = scene.undo_depth();
  scene.trigger("editPasteAction");

  CHECK(scene.order() == kUnchangedOrder);
  CHECK(scene.undo_depth() == undo_before + 1);
  CHECK(scene.canvas->has_selection());
  CHECK(near_gray(scene.mask("Picture", kGrayX, 12), 128.0));
  CHECK(scene.mask("Picture", kBlackX, 12) == 0.0);
  CHECK(scene.mask("Picture", kClearX, 12) == 0.0);
  // Half selected: halfway from the white mask to the black band.
  CHECK(std::abs(scene.mask("Picture", kBlackX, 25) - 127.0) <= 1.5);
  // Not selected.
  CHECK(scene.mask("Picture", kBlackX, 35) == 255.0);
  CHECK(scene.mask("Picture", kWhiteX, 12) == 255.0);
  CHECK(scene.mask("Picture", 80, 60) == 255.0);
}

void ui_layer_mask_paste_takes_image_from_another_app() {
  MaskFillWindow scene(mask_fill_document());
  scene.select_mask(QStringLiteral("Picture"));
  QImage image(20, 10, QImage::Format_RGBA8888);
  image.fill(QColor(255, 255, 255, 255));
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 10; x < image.width(); ++x) {
      image.setPixelColor(x, y, QColor(255, 255, 255, 0));
    }
  }
  QApplication::clipboard()->setImage(image);
  QApplication::processEvents();
  scene.trigger("editPasteAction");

  // Centered, as a pasted picture is.
  const QPoint origin((kWidth - image.width()) / 2, (kHeight - image.height()) / 2);
  CHECK(scene.order() == kUnchangedOrder);
  CHECK(scene.mask("Picture", origin.x() + 4, origin.y() + 4) == 255.0);
  CHECK(scene.mask("Picture", origin.x() + 14, origin.y() + 4) == 0.0);
  CHECK(scene.mask("Picture", origin.x() - 2, origin.y() + 4) == 0.0);
  CHECK(scene.undo_depth() == 1);
}

void ui_layer_mask_paste_adds_layer_when_mask_is_not_selected() {
  // The layer's picture is the target.
  {
    MaskFillWindow scene(mask_fill_document());
    scene.copy_layer(QStringLiteral("Map"));
    click_layer_row_thumbnail(*scene.list, QStringLiteral("Picture"), QStringLiteral("layerContentThumbnail"));
    CHECK(scene.canvas->layer_edit_target() == CanvasWidget::LayerEditTarget::Content);
    scene.trigger("editPasteAction");
    CHECK(scene.document().layers().size() == 4U);
    check_white_mask(scene, "Picture");
  }
  // Quick Mask is over the mask: Paste stays off, as with any other target under it.
  {
    MaskFillWindow scene(mask_fill_document());
    scene.copy_layer(QStringLiteral("Map"));
    scene.select_mask(QStringLiteral("Picture"));
    scene.trigger("selectQuickMaskAction");
    CHECK(scene.canvas->quick_mask_active());
    scene.trigger("editPasteAction");
    CHECK(scene.order() == kUnchangedOrder);
    check_white_mask(scene, "Picture");
  }
}

void ui_layer_mask_fill_refuses_empty_sources_and_locked_targets() {
  auto source = mask_fill_document();
  source.add_pixel_layer("Empty", solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  patchy::AdjustmentSettings invert;
  invert.kind = patchy::AdjustmentKind::Invert;
  patchy::Layer adjustment(source.allocate_layer_id(), "Inverted", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(adjustment, invert);
  source.add_layer(std::move(adjustment));
  MaskFillWindow scene(std::move(source));
  const auto order = scene.order();

  for (const auto* name : {"Empty", "Inverted"}) {
    CHECK(scene.drop({scene.layer(name).id()}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));
    check_white_mask(scene, "Picture");
    CHECK(scene.status().contains(QStringLiteral("nothing visible")));
  }
  scene.copy_layer(QStringLiteral("Inverted"));
  scene.select_mask(QStringLiteral("Picture"));
  scene.trigger("editPasteAction");
  check_white_mask(scene, "Picture");
  CHECK(scene.status().contains(QStringLiteral("nothing visible")));
  CHECK(scene.order() == order);
  CHECK(scene.undo_depth() == 0);

  // A locked target refuses both ways, as painting on it does.
  scene.copy_layer(QStringLiteral("Map"));
  patchy::set_layer_locks_image_pixels(*Access::document(scene.window).find_layer(scene.layer("Picture").id()), true);
  scene.select_mask(QStringLiteral("Picture"));
  scene.trigger("editPasteAction");
  check_white_mask(scene, "Picture");
  CHECK(scene.status().contains(QStringLiteral("locked")));
  CHECK(scene.drop({scene.layer("Map").id()}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));
  check_white_mask(scene, "Picture");
  CHECK(scene.status().contains(QStringLiteral("locked")));
  CHECK(scene.order() == order);
  CHECK(scene.undo_depth() == 0);
}

void ui_layer_mask_fill_follows_document_depth() {
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  for (const auto depth : {patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    for (const bool dropped : {false, true}) {
      auto source = mask_fill_document();
      patchy::convert_document_depth(source, depth);
      MaskFillWindow scene(std::move(source));
      if (dropped) {
        CHECK(scene.drop({scene.layer("Map").id()}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));
      } else {
        scene.copy_layer(QStringLiteral("Map"));
        scene.select_mask(QStringLiteral("Picture"));
        scene.trigger("editPasteAction");
      }
      CHECK(scene.order() == kUnchangedOrder);
      check_map_in_mask(scene, "Picture");
      CHECK(scene.layer("Picture").mask()->pixels.format().bit_depth == depth);
      CHECK(patchy::document_depth_problems(scene.document()).empty());
    }
  }
  // An 8-bit picture from another app into a 16-bit mask.
  auto source = mask_fill_document();
  patchy::convert_document_depth(source, patchy::BitDepth::UInt16);
  MaskFillWindow scene(std::move(source));
  scene.select_mask(QStringLiteral("Picture"));
  QImage image(kWidth, kHeight, QImage::Format_RGB32);
  image.fill(QColor(128, 128, 128));
  QApplication::clipboard()->setImage(image);
  QApplication::processEvents();
  scene.trigger("editPasteAction");
  CHECK(std::abs(scene.mask("Picture", 40, 40) - 128.0) <= 0.1);
  CHECK(patchy::document_depth_problems(scene.document()).empty());
}

void ui_layer_mask_drop_fills_mask_and_leaves_source() {
  for (const bool hidden : {false, true}) {
    auto source = mask_fill_document();
    source.layers().back().set_visible(!hidden);
    MaskFillWindow scene(std::move(source));
    const auto map_id = scene.layer("Map").id();
    CHECK(scene.drop({map_id}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));

    CHECK(scene.order() == kUnchangedOrder);
    check_map_in_mask(scene, "Picture");
    CHECK(scene.undo_depth() == 1);
    CHECK(scene.layer("Map").id() == map_id);
    CHECK(scene.layer("Map").visible() == !hidden);
    CHECK((scene.layer("Map").bounds() == patchy::ui::to_core_rect(kMapRect)));
    CHECK(scene.status().contains(QStringLiteral("Picture")) && scene.status().contains(QStringLiteral("Map")));

    Access::undo(scene.window);
    QApplication::processEvents();
    check_white_mask(scene, "Picture");
    CHECK(scene.order() == kUnchangedOrder);
  }
}

// An active selection does not limit a drop: the mask is replaced as a whole.
void ui_layer_mask_drop_ignores_active_selection() {
  MaskFillWindow scene(mask_fill_document());
  scene.canvas->apply_grayscale_to_selection(selection_coverage({{QRect(60, 50, 10, 10), 255}}));
  CHECK(scene.drop({scene.layer("Map").id()}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));
  check_map_in_mask(scene, "Picture");
  CHECK(scene.canvas->has_selection());
}

// Folders work on both ends, and an adjustment layer's mask takes a picture too.
void ui_layer_mask_drop_handles_folders_and_adjustments() {
  auto source = mask_fill_document();
  auto map = source.layers().back();
  source.layers().pop_back();
  patchy::Layer folder(source.allocate_layer_id(), "Set", patchy::LayerKind::Group);
  folder.add_child(std::move(map));
  folder.set_mask(white_mask(kWidth, kHeight));
  const auto folder_id = folder.id();
  source.add_layer(std::move(folder));
  patchy::AdjustmentSettings invert;
  invert.kind = patchy::AdjustmentKind::Invert;
  patchy::Layer adjustment(source.allocate_layer_id(), "Inverted", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(adjustment, invert);
  adjustment.set_mask(white_mask(kWidth, kHeight));
  source.add_layer(std::move(adjustment));
  source.set_active_layer(folder_id);
  MaskFillWindow scene(std::move(source));
  const auto order = scene.order();

  CHECK(scene.drop({folder_id}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));
  check_map_in_mask(scene, "Picture");
  // The adjustment works on the whole canvas until its mask holds it to the map.
  check_canvas(scene, QPoint(80, 60), QColor(0, 0, 0));
  CHECK(scene.drop({folder_id}, scene.mask_thumbnail(QStringLiteral("Inverted")).center()));
  check_map_in_mask(scene, "Inverted");
  check_canvas(scene, QPoint(80, 60), QColor(255, 255, 255));
  check_white_mask(scene, "Set");
  // "Picture" now shows red in the white band only; red is dark, so little of the folder shows.
  CHECK(scene.drop({scene.layer("Picture").id()}, scene.mask_thumbnail(QStringLiteral("Set")).center()));
  CHECK(std::abs(scene.mask("Set", kWhiteX, kMapY) - 86.0) <= 2.0);
  CHECK(scene.mask("Set", kBlackX, kMapY) == 0.0);
  CHECK(scene.order() == order);
  CHECK(scene.undo_depth() == 3);
}

// What a drop on the thumbnail does not take: the layer's own mask, an Alt-drag (a duplicate),
// several layers and the rest of the row (an ordinary move).
void ui_layer_mask_drop_leaves_other_drops_alone() {
  {
    MaskFillWindow scene(mask_fill_document());
    CHECK(scene.drop({scene.layer("Picture").id()}, scene.mask_thumbnail(QStringLiteral("Picture")).center()));
    check_white_mask(scene, "Picture");
    CHECK(scene.order() == kUnchangedOrder);
    CHECK(scene.undo_depth() == 0);
  }
  {
    MaskFillWindow scene(mask_fill_document());
    CHECK(scene.drop({scene.layer("Map").id()}, scene.mask_thumbnail(QStringLiteral("Picture")).center(),
                     Qt::AltModifier));
    check_white_mask(scene, "Picture");
    CHECK(scene.document().layers().size() == 4U);
  }
  {
    auto source = mask_fill_document();
    source.add_pixel_layer("Extra", solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 90)));
    MaskFillWindow scene(std::move(source));
    CHECK(scene.drop({scene.layer("Extra").id(), scene.layer("Map").id()},
                     scene.mask_thumbnail(QStringLiteral("Picture")).center()));
    check_white_mask(scene, "Picture");
    CHECK(scene.document().layers().size() == 4U);
  }
  {
    MaskFillWindow scene(mask_fill_document());
    CHECK(scene.drop({scene.layer("Map").id()}, scene.row_top(QStringLiteral("Background"))));
    check_white_mask(scene, "Picture");
    CHECK((scene.order() == std::vector<std::string>{"Background", "Map", "Picture"}));
    CHECK(scene.undo_depth() == 1);
  }
}

void ui_layer_mask_drop_highlights_thumbnail() {
  auto source = mask_fill_document();
  source.add_pixel_layer("Extra", solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 90)));
  MaskFillWindow scene(std::move(source));
  const auto map_id = scene.layer("Map").id();
  const auto thumbnail = scene.mask_thumbnail(QStringLiteral("Picture"));
  const auto beside = scene.row_top(QStringLiteral("Background"));
  {
    HeldLayerDrag drag(scene, {map_id}, beside);
    CHECK(!drag.highlights_mask());
    CHECK(drag.shows("layerDropInsertionIndicator"));
    CHECK(drag.action() == Qt::MoveAction);
    const auto plain = capture_widget_artifact("ui_layer_mask_drop_beside_thumbnail", *scene.list);

    // Over the thumbnail its frame takes the place of the insertion line.
    drag.move(thumbnail.center());
    CHECK(drag.highlights_mask());
    CHECK(!drag.shows("layerDropInsertionIndicator"));
    CHECK(!drag.shows("layerDropFolderHighlightIndicator"));
    CHECK(drag.action() == Qt::CopyAction);
    const auto* highlight = scene.list->findChild<QWidget*>(QStringLiteral("layerDropMaskHighlightIndicator"));
    CHECK(highlight != nullptr && highlight->geometry().contains(thumbnail));
    const auto lit = capture_widget_artifact("ui_layer_mask_drop_highlight", *scene.list);
    // Framed and tinted, with the white mask still showing through.
    const auto center = scene.list->viewport()->mapTo(scene.list, thumbnail.center());
    CHECK(lit.pixelColor(center) != plain.pixelColor(center));
    CHECK(lit.pixelColor(center).lightness() > 160);

    drag.move(beside);
    CHECK(!drag.highlights_mask());
    CHECK(drag.shows("layerDropInsertionIndicator"));
    drag.move(thumbnail.center());
    CHECK(drag.highlights_mask());
    drag.leave();
    CHECK(!drag.highlights_mask());
    CHECK(!drag.shows("layerDropInsertionIndicator"));
  }
  // Drags the thumbnail does not take look like any other drop on the row.
  {
    HeldLayerDrag drag(scene, {map_id}, thumbnail.center(), Qt::AltModifier);
    CHECK(!drag.highlights_mask());
    drag.leave();
  }
  {
    HeldLayerDrag drag(scene, {scene.layer("Extra").id(), map_id}, thumbnail.center());
    CHECK(!drag.highlights_mask());
    drag.leave();
  }
  {
    HeldLayerDrag drag(scene, {scene.layer("Picture").id()}, thumbnail.center());
    CHECK(!drag.highlights_mask());
    drag.leave();
  }
  // The drop itself clears it.
  CHECK(scene.drop({map_id}, thumbnail.center()));
  const auto* highlight = scene.list->findChild<QWidget*>(QStringLiteral("layerDropMaskHighlightIndicator"));
  CHECK(highlight != nullptr && !highlight->isVisible());
  check_map_in_mask(scene, "Picture");
}

// A picture with a mask and a hidden layer of white, gray, black and transparent areas over it,
// at a size worth looking at: the whole window mid-drag, after the drop and after a paste.
patchy::Document landscape_document() {
  constexpr int width = 480;
  constexpr int height = 320;
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(244, 238, 226)));
  QImage landscape(width, height, QImage::Format_RGBA8888);
  {
    QPainter painter(&landscape);
    painter.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, height);
    sky.setColorAt(0.0, QColor(38, 92, 160));
    sky.setColorAt(0.7, QColor(250, 176, 110));
    painter.fillRect(landscape.rect(), sky);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 236, 170));
    painter.drawEllipse(QPointF(330, 130), 34, 34);
    const auto hill = [&painter](QColor color, double left, double middle, double right) {
      QPainterPath path(QPointF(0, height));
      path.lineTo(0, left);
      path.quadTo(width * 0.4, middle, width, right);
      path.lineTo(width, height);
      painter.fillPath(path, color);
    };
    hill(QColor(70, 104, 120), 190, 120, 230);
    hill(QColor(34, 74, 72), 280, 190, 240);
  }
  patchy::Layer picture(document.allocate_layer_id(), "Landscape", patchy::ui::pixels_from_image_rgba(landscape));
  picture.set_mask(white_mask(width, height));
  document.add_layer(std::move(picture));
  QImage shapes(width, height, QImage::Format_RGBA8888);
  shapes.fill(Qt::transparent);
  {
    QPainter painter(&shapes);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawEllipse(QPointF(160, 160), 130, 130);
    painter.setBrush(Qt::black);
    painter.drawRect(QRectF(120, 180, 80, 40));
    painter.setBrush(QColor(128, 128, 128));
    painter.drawRoundedRect(QRectF(310, 60, 140, 200), 18, 18);
  }
  patchy::Layer layer(document.allocate_layer_id(), "Gray shapes", patchy::ui::pixels_from_image_rgba(shapes));
  layer.set_visible(false);
  document.add_layer(std::move(layer));
  document.set_active_layer(document.layers().back().id());
  return document;
}

void show_landscape(MaskFillWindow& scene) {
  scene.window.resize(1280, 800);
  QApplication::processEvents();
  scene.canvas->fit_to_view();
  QApplication::processEvents();
}

void check_shapes_in_landscape_mask(MaskFillWindow& scene) {
  CHECK(scene.document().layers().size() == 3U);
  CHECK(scene.mask("Landscape", 160, 80) == 255.0);
  CHECK(scene.mask("Landscape", 160, 200) == 0.0);
  CHECK(near_gray(scene.mask("Landscape", 380, 160), 128.0));
  CHECK(scene.mask("Landscape", 300, 10) == 0.0);
}

void ui_layer_mask_drop_shows_in_window() {
  MaskFillWindow scene(landscape_document());
  show_landscape(scene);
  const auto id = scene.layer("Gray shapes").id();
  const auto position = scene.mask_thumbnail(QStringLiteral("Landscape")).center();
  {
    HeldLayerDrag drag(scene, {id}, position);
    save_widget_artifact("ui_layer_mask_fill_window_drag", scene.window);
    drag.leave();
  }
  CHECK(scene.drop({id}, position));
  save_widget_artifact("ui_layer_mask_fill_window_drop", scene.window);
  check_shapes_in_landscape_mask(scene);
}

void ui_layer_mask_paste_shows_in_window() {
  MaskFillWindow scene(landscape_document());
  show_landscape(scene);
  scene.copy_layer(QStringLiteral("Gray shapes"));
  scene.select_mask(QStringLiteral("Landscape"));
  scene.trigger("editPasteAction");
  save_widget_artifact("ui_layer_mask_fill_window_paste", scene.window);
  check_shapes_in_landscape_mask(scene);
}

}  // namespace

std::vector<patchy::test::TestCase> layer_mask_fill_tests() {
  return {
      {"ui_layer_mask_paste_fills_mask_from_copied_layer", ui_layer_mask_paste_fills_mask_from_copied_layer},
      {"ui_layer_mask_paste_keeps_mask_parameters", ui_layer_mask_paste_keeps_mask_parameters},
      {"ui_layer_mask_paste_fills_mask_from_copied_pixels", ui_layer_mask_paste_fills_mask_from_copied_pixels},
      {"ui_layer_mask_paste_stays_inside_active_selection", ui_layer_mask_paste_stays_inside_active_selection},
      {"ui_layer_mask_paste_takes_image_from_another_app", ui_layer_mask_paste_takes_image_from_another_app},
      {"ui_layer_mask_paste_adds_layer_when_mask_is_not_selected",
       ui_layer_mask_paste_adds_layer_when_mask_is_not_selected},
      {"ui_layer_mask_fill_refuses_empty_sources_and_locked_targets",
       ui_layer_mask_fill_refuses_empty_sources_and_locked_targets},
      {"ui_layer_mask_fill_follows_document_depth", ui_layer_mask_fill_follows_document_depth},
      {"ui_layer_mask_drop_fills_mask_and_leaves_source", ui_layer_mask_drop_fills_mask_and_leaves_source},
      {"ui_layer_mask_drop_ignores_active_selection", ui_layer_mask_drop_ignores_active_selection},
      {"ui_layer_mask_drop_handles_folders_and_adjustments", ui_layer_mask_drop_handles_folders_and_adjustments},
      {"ui_layer_mask_drop_leaves_other_drops_alone", ui_layer_mask_drop_leaves_other_drops_alone},
      {"ui_layer_mask_drop_highlights_thumbnail", ui_layer_mask_drop_highlights_thumbnail},
      {"ui_layer_mask_drop_shows_in_window", ui_layer_mask_drop_shows_in_window},
      {"ui_layer_mask_paste_shows_in_window", ui_layer_mask_paste_shows_in_window},
  };
}
