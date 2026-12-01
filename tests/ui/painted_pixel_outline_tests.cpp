// View > Show > Painted Pixel Outline (GitHub discussion 745,
// docs/painted-pixel-outline.md): what it marks, when it draws, its caches, its settings
// and that it never reaches the document or a saved file.
#include "core/layer.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/painted_pixel_outline.hpp"
#include "ui/qt_paths.hpp"
#include "ui/view_extras.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QImage>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <list>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::run_script;
using patchy::LayerId;
using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::PaintedPixelOutlineStyle;
using patchy::ui::ViewExtra;

// Colors nothing else on the canvas draws.
const QColor kMark(1, 250, 173);
const QColor kOtherMark(250, 120, 3);
const QColor kInk(90, 60, 200);

patchy::PixelBuffer transparent(int width, int height, patchy::PixelFormat format = patchy::PixelFormat::rgba8()) {
  patchy::PixelBuffer pixels(width, height, format);
  pixels.clear(0);
  return pixels;
}

void set_pixel(patchy::PixelBuffer& pixels, int x, int y, std::uint8_t alpha) {
  auto* pixel = pixels.pixel(x, y);
  pixel[0] = static_cast<std::uint8_t>(kInk.red());
  pixel[1] = static_cast<std::uint8_t>(kInk.green());
  pixel[2] = static_cast<std::uint8_t>(kInk.blue());
  pixel[3] = alpha;
}

void fill(patchy::PixelBuffer& pixels, QRect rect, std::uint8_t alpha = 255) {
  for (int y = rect.top(); y <= rect.bottom(); ++y) {
    for (int x = rect.left(); x <= rect.right(); ++x) {
      set_pixel(pixels, x, y, alpha);
    }
  }
}

QImage grab(CanvasWidget& canvas) {
  QApplication::processEvents();
  return canvas.grab().toImage().convertToFormat(QImage::Format_RGB32);
}

int count_color(const QImage& image, QColor color, QRect area) {
  int count = 0;
  area = area.intersected(image.rect());
  for (int y = area.top(); y <= area.bottom(); ++y) {
    for (int x = area.left(); x <= area.right(); ++x) {
      count += image.pixelColor(x, y) == color ? 1 : 0;
    }
  }
  return count;
}

int count_color(const QImage& image, QColor color) {
  return count_color(image, color, image.rect());
}

// Marks within `reach` logical pixels of a document pixel's center.
int marks_near(const CanvasWidget& canvas, const QImage& image, QPoint pixel, QColor color = kMark, double reach = 8.0) {
  const auto center = canvas.widget_position_f(QPointF(pixel) + QPointF(0.5, 0.5)) * image.devicePixelRatio();
  const auto half = static_cast<int>(std::ceil(reach * image.devicePixelRatio()));
  return count_color(image, color, QRect(center.toPoint() - QPoint(half, half), QSize(2 * half + 1, 2 * half + 1)));
}

// The smallest rect holding every mark.
QRect mark_bounds(const QImage& image) {
  QRect bounds;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      if (image.pixelColor(x, y) == kMark) {
        bounds |= QRect(x, y, 1, 1);
      }
    }
  }
  return bounds;
}

void show_outline(CanvasWidget& canvas, int width = 3) {
  canvas.set_painted_pixel_outline_style(PaintedPixelOutlineStyle{kMark, width});
  canvas.set_painted_pixel_outline_visible(true);
}

// Starts every MainWindow test from the defaults and puts the user's values back.
std::list<SettingsValueRestorer> clear_outline_settings() {
  std::list<SettingsValueRestorer> restorers;
  for (const char* key : {"view/paintedPixelOutline", "view/paintedPixelOutlineColor", "view/paintedPixelOutlineWidth",
                          "view/extras/paintedPixelOutline"}) {
    restorers.emplace_back(QLatin1String(key));
    patchy::ui::app_settings().remove(QLatin1String(key));
  }
  return restorers;
}

// One element with a faint stray pixel, one without.
struct ElementDocument {
  patchy::Document document{400, 300, patchy::PixelFormat::rgba8()};
  LayerId clean{};
  LayerId dirty{};
  static constexpr QPoint kStray{350, 40};

  ElementDocument() {
    auto clean_pixels = transparent(400, 300);
    fill(clean_pixels, QRect(60, 100, 90, 80));
    clean = document.add_pixel_layer("Clean", std::move(clean_pixels)).id();
    auto dirty_pixels = transparent(400, 300);
    fill(dirty_pixels, QRect(200, 100, 90, 80));
    set_pixel(dirty_pixels, kStray.x(), kStray.y(), 1);
    dirty = document.add_pixel_layer("Dirty", std::move(dirty_pixels)).id();
    document.set_active_layer(dirty);
  }
};

void ui_painted_pixel_outline_marks_lone_faint_pixels_at_any_zoom_and_angle() {
  patchy::Document document(1200, 900, patchy::PixelFormat::rgba8());
  auto pixels = transparent(1200, 900);
  std::vector<QPoint> strays;
  for (int row = 0; row < 5; ++row) {
    for (int column = 0; column < 7; ++column) {
      // Uneven steps, so the pixels fall at many different places within a screen pixel.
      strays.emplace_back(97 + column * 163 + row * 5, 83 + row * 171 + column * 7);
      set_pixel(pixels, strays.back().x(), strays.back().y(), 1);
    }
  }
  const auto id = document.add_pixel_layer("Dust", std::move(pixels)).id();
  document.set_active_layer(id);
  CanvasWidget canvas;
  canvas.resize(900, 700);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();

  canvas.center_document_in_view();
  const auto plain = grab(canvas);
  CHECK(count_color(plain, kMark) == 0);
  show_outline(canvas);
  for (const double angle : {0.0, 90.0, 30.0, -63.5}) {
    canvas.set_view_rotation(angle);
    for (const double zoom : {0.1, 0.137, 0.21, 0.333, 0.5, 0.77, 1.0, 1.5, 2.0}) {
      canvas.center_view_on_document_point(QPointF(600.0, 450.0), zoom);
      const auto image = grab(canvas);
      const auto inside = canvas.rect().adjusted(60, 60, -60, -60);
      int visible = 0;
      int missing = 0;
      for (const auto& stray : strays) {
        if (!inside.contains(canvas.widget_position_f(QPointF(stray) + QPointF(0.5, 0.5)).toPoint())) {
          continue;
        }
        ++visible;
        missing += marks_near(canvas, image, stray) >= 16 ? 0 : 1;
      }
      CHECK(visible > 0);
      CHECK(missing == 0);
      if (missing != 0) {
        std::printf("  note: %d of %d marks missing at zoom %.3f, angle %.1f\n", missing, visible, zoom, angle);
      }
    }
  }
  canvas.center_view_on_document_point(QPointF(600.0, 450.0), 0.21);
  save_widget_artifact("painted_pixel_outline_rotated", canvas);

  // Far out: the whole document is a handful of screen pixels and still marked.
  canvas.set_view_rotation(0.0);
  canvas.center_view_on_document_point(QPointF(600.0, 450.0), 0.005);
  CHECK(count_color(grab(canvas), kMark) >= 16);
}

void ui_painted_pixel_outline_rings_the_pixel_when_zoomed_in() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  auto pixels = transparent(64, 48);
  set_pixel(pixels, 30, 20, 1);
  document.set_active_layer(document.add_pixel_layer("Dust", std::move(pixels)).id());
  CanvasWidget canvas;
  canvas.resize(700, 560);
  canvas.set_document(&document);
  canvas.set_pixel_grid_visible(false);
  canvas.show();
  for (const double zoom : {1.0, 2.0, 5.0, 8.0, 12.0}) {
    canvas.set_painted_pixel_outline_visible(false);
    canvas.center_view_on_document_point(QPointF(30.5, 20.5), zoom);
    const auto plain = grab(canvas);
    for (const int width : {1, 3, 10}) {
      show_outline(canvas, width);
      const auto image = grab(canvas);
      const auto ratio = image.devicePixelRatio();
      const auto from = canvas.widget_position_f(QPointF(30.0, 20.0)) * ratio;
      const auto to = canvas.widget_position_f(QPointF(31.0, 21.0)) * ratio;
      const auto border = std::max(1, qRound(width * ratio));
      const auto bounds = mark_bounds(image);
      // Outside the pixel on every side, by the chosen width and no more.
      CHECK(std::abs(bounds.left() - (from.x() - border)) <= 1.0);
      CHECK(std::abs(bounds.top() - (from.y() - border)) <= 1.0);
      CHECK(std::abs(bounds.right() + 1 - (to.x() + border)) <= 1.0);
      CHECK(std::abs(bounds.bottom() + 1 - (to.y() + border)) <= 1.0);
      // The pixel itself is never covered: it looks as it does without the outline.
      const auto center = ((from + to) / 2.0).toPoint();
      const QPoint sample(static_cast<int>(std::floor((from.x() + to.x()) / 2.0)),
                          static_cast<int>(std::floor((from.y() + to.y()) / 2.0)));
      CHECK(bounds.contains(center));
      CHECK(image.pixelColor(sample) == plain.pixelColor(sample));
    }
  }
  save_widget_artifact("painted_pixel_outline_zoomed_in", canvas);
}

void ui_painted_pixel_outline_sees_16_bit_alpha_below_one_8_bit_step() {
  const patchy::PixelFormat format{patchy::ColorMode::RGB, patchy::BitDepth::UInt16, 4};
  patchy::Document document(200, 150, format);
  auto pixels = transparent(200, 150, format);
  const std::uint16_t alpha = 1;  // of 65535
  std::memcpy(pixels.pixel(120, 70) + 3 * sizeof(std::uint16_t), &alpha, sizeof(alpha));
  document.set_active_layer(document.add_pixel_layer("Deep dust", std::move(pixels)).id());
  CanvasWidget canvas;
  canvas.resize(500, 400);
  canvas.set_document(&document);
  canvas.show();
  canvas.center_document_in_view();
  show_outline(canvas);
  for (const double zoom : {0.5, 1.0, 2.0}) {
    canvas.center_view_on_document_point(QPointF(100.0, 75.0), zoom);
    CHECK(marks_near(canvas, grab(canvas), QPoint(120, 70)) >= 16);
  }
}

void ui_painted_pixel_outline_repaints_reuse_its_caches() {
  patchy::Document document(800, 600, patchy::PixelFormat::rgba8());
  auto pixels = transparent(800, 600);
  fill(pixels, QRect(300, 200, 120, 90));
  set_pixel(pixels, 500, 400, 1);
  const auto id = document.add_pixel_layer("Element", std::move(pixels)).id();
  document.set_active_layer(id);
  CanvasWidget canvas;
  canvas.resize(640, 480);
  canvas.set_document(&document);
  canvas.show();
  canvas.center_document_in_view();
  (void)grab(canvas);
  CHECK(canvas.render_cache_diagnostics().painted_pixel_scans == 0);  // off does no work
  show_outline(canvas);
  (void)grab(canvas);
  const auto first = canvas.render_cache_diagnostics();
  CHECK(first.painted_pixel_scans == 1);
  const auto pixel_revision = std::as_const(document).find_layer(id)->pixel_revision();
  const auto content_revision = std::as_const(document).find_layer(id)->content_revision();

  for (int i = 0; i < 5; ++i) {
    canvas.update(QRect(10 * i, 20, 60, 60));
    QApplication::processEvents();
    (void)grab(canvas);
  }
  auto now = canvas.render_cache_diagnostics();
  CHECK(now.painted_pixel_scans == first.painted_pixel_scans);
  CHECK(now.painted_pixel_frames == first.painted_pixel_frames);
  CHECK(std::as_const(document).find_layer(id)->pixel_revision() == pixel_revision);
  CHECK(std::as_const(document).find_layer(id)->content_revision() == content_revision);

  // A new view or style draws one new frame from the same scan.
  canvas.center_view_on_document_point(QPointF(400.0, 300.0), 0.6);
  (void)grab(canvas);
  canvas.set_painted_pixel_outline_style(PaintedPixelOutlineStyle{kMark, 5});
  (void)grab(canvas);
  now = canvas.render_cache_diagnostics();
  CHECK(now.painted_pixel_scans == first.painted_pixel_scans);
  CHECK(now.painted_pixel_frames == first.painted_pixel_frames + 2);

  // A style edit changes no pixels, and a nudge only moves them.
  document.find_layer(id)->layer_style().effects_visible = !document.find_layer(id)->layer_style().effects_visible;
  canvas.document_changed();
  (void)grab(canvas);
  CHECK(canvas.render_cache_diagnostics().painted_pixel_scans == first.painted_pixel_scans);
  CHECK(marks_near(canvas, grab(canvas), QPoint(500, 400)) >= 16);

  // A pixel edit scans again.
  set_pixel(document.find_layer(id)->pixels(), 100, 100, 1);
  canvas.document_changed();
  CHECK(marks_near(canvas, grab(canvas), QPoint(100, 100)) >= 16);
  CHECK(canvas.render_cache_diagnostics().painted_pixel_scans == first.painted_pixel_scans + 1);
}

void ui_painted_pixel_outline_follows_what_the_layer_shows() {
  patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
  auto pixels = transparent(300, 200);
  fill(pixels, QRect(20, 20, 30, 30));
  set_pixel(pixels, 250, 150, 1);
  const auto id = document.add_pixel_layer("Element", std::move(pixels)).id();
  patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
  const auto group_id = group.id();
  patchy::Layer child(document.allocate_layer_id(), "Child", transparent(300, 200));
  set_pixel(child.pixels(), 40, 150, 1);
  const auto child_id = child.id();
  group.add_child(std::move(child));
  document.add_layer(std::move(group));
  const auto background =
      document.add_pixel_layer("Background", solid_pixels(300, 200, patchy::PixelFormat::rgb8(), Qt::white)).id();
  document.set_active_layer(id);
  CanvasWidget canvas;
  canvas.resize(500, 400);
  canvas.set_document(&document);
  canvas.show();
  canvas.center_view_on_document_point(QPointF(150.0, 100.0), 1.0);
  show_outline(canvas);
  const auto edited = [&] {
    canvas.document_changed();
    return grab(canvas);
  };
  CHECK(marks_near(canvas, edited(), QPoint(250, 150)) >= 16);

  // Opacity and fill are ignored; a mask that hides the pixel is not.
  document.find_layer(id)->set_opacity(0.0F);
  CHECK(marks_near(canvas, edited(), QPoint(250, 150)) >= 16);
  document.find_layer(id)->set_opacity(1.0F);
  patchy::PixelBuffer mask(300, 200, patchy::PixelFormat::gray8());
  mask.clear(255);
  *mask.pixel(250, 150) = 0;
  document.find_layer(id)->set_mask(patchy::LayerMask{patchy::Rect::from_size(300, 200), mask, 255, false});
  auto image = edited();
  CHECK(marks_near(canvas, image, QPoint(250, 150)) == 0);
  CHECK(marks_near(canvas, image, QPoint(20, 20)) > 0);
  document.find_layer(id)->mask()->disabled = true;
  CHECK(marks_near(canvas, edited(), QPoint(250, 150)) >= 16);

  // Nothing for a hidden layer, a layer in a hidden group, a group or a layer without alpha.
  document.find_layer(id)->set_visible(false);
  CHECK(count_color(edited(), kMark) == 0);
  document.find_layer(id)->set_visible(true);
  document.set_active_layer(child_id);
  CHECK(marks_near(canvas, edited(), QPoint(40, 150)) >= 16);
  document.find_layer(group_id)->set_visible(false);
  CHECK(count_color(edited(), kMark) == 0);
  document.find_layer(group_id)->set_visible(true);
  for (const auto other : {group_id, background}) {
    document.set_active_layer(other);
    CHECK(count_color(edited(), kMark) == 0);
  }

  // Beyond the canvas only with Content Outside Canvas on.
  document.set_active_layer(child_id);
  document.find_layer(child_id)->set_bounds(patchy::Rect{270, 0, 300, 200});
  CHECK(count_color(edited(), kMark) == 0);
  canvas.set_show_outside_canvas(true);
  CHECK(marks_near(canvas, edited(), QPoint(310, 150)) >= 16);
  canvas.set_show_outside_canvas(false);
  CHECK(count_color(edited(), kMark) == 0);
}

void ui_painted_pixel_outline_updates_after_a_stroke_and_undo() {
  const auto restorers = clear_outline_settings();
  patchy::ui::app_settings().setValue(QStringLiteral("view/paintedPixelOutline"), true);
  patchy::ui::app_settings().setValue(QStringLiteral("view/paintedPixelOutlineColor"), kMark);
  patchy::ui::MainWindow window;
  show_window(window);
  ElementDocument scene;
  window.add_document_session(std::move(scene.document), QStringLiteral("Stroke"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  canvas->set_view_zoom_centered(1.0);
  canvas->center_document_in_view();
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));

  require_action(window, "toolEraserAction")->trigger();
  canvas->set_brush_size(9);
  canvas->set_brush_softness(0);
  QApplication::processEvents();
  const auto at = canvas->widget_position_f(QPointF(ElementDocument::kStray) + QPointF(0.5, 0.5)).toPoint();
  const auto scans = canvas->render_cache_diagnostics().painted_pixel_scans;
  send_mouse(*canvas, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, at + QPoint(3, 0), Qt::NoButton, Qt::LeftButton);
  (void)grab(*canvas);
  CHECK(canvas->render_cache_diagnostics().painted_pixel_scans == scans);  // none during the stroke
  send_mouse(*canvas, QEvent::MouseButtonRelease, at + QPoint(3, 0), Qt::LeftButton, Qt::NoButton);
  auto image = grab(*canvas);
  CHECK(marks_near(*canvas, image, ElementDocument::kStray) == 0);
  CHECK(marks_near(*canvas, image, QPoint(200, 100)) > 0);
  CHECK(canvas->render_cache_diagnostics().painted_pixel_scans == scans + 1);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 1U);

  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);
}

void ui_painted_pixel_outline_follows_layers_documents_and_extras() {
  const auto restorers = clear_outline_settings();
  patchy::ui::app_settings().setValue(QStringLiteral("view/paintedPixelOutlineColor"), kMark);
  patchy::ui::MainWindow window;
  show_window(window);
  ElementDocument first;
  const auto clean = first.clean;
  const auto dirty = first.dirty;
  window.add_document_session(std::move(first.document), QStringLiteral("First"));
  const auto settle = [](CanvasWidget& canvas) {
    QApplication::processEvents();
    canvas.set_view_zoom_centered(1.0);
    canvas.center_document_in_view();
  };
  auto* canvas = require_canvas(window);
  settle(*canvas);

  auto* action = require_action(window, "viewTogglePaintedPixelOutlineAction");
  CHECK(action->isCheckable() && !action->isChecked());
  CHECK(action->menuRole() == QAction::NoRole);
  CHECK(action->shortcut().isEmpty());
  CHECK(require_hotkey_action(window, QStringLiteral("view.painted_pixel_outline")) == action);
  CHECK(count_color(grab(*canvas), kMark) == 0);
  action->trigger();
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);

  // Another layer, through the Layers panel, with nothing else clicked.
  MainWindowTestAccess::select_layers(window, {clean}, clean);
  auto image = grab(*canvas);
  CHECK(marks_near(*canvas, image, ElementDocument::kStray) == 0);
  CHECK(marks_near(*canvas, image, QPoint(60, 100)) > 0);
  MainWindowTestAccess::select_layers(window, {dirty}, dirty);
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);

  // Another document, opened while it is on, and back.
  ElementDocument second;
  second.document.set_active_layer(second.clean);
  window.add_document_session(std::move(second.document), QStringLiteral("Second"));
  auto* second_canvas = require_canvas(window);
  CHECK(second_canvas != canvas);
  settle(*second_canvas);
  image = grab(*second_canvas);
  CHECK(marks_near(*second_canvas, image, ElementDocument::kStray) == 0);
  CHECK(marks_near(*second_canvas, image, QPoint(60, 100)) > 0);
  MainWindowTestAccess::activate_canvas(window, canvas);
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);

  // Extras hides it while Show Extras Options covers it.
  auto* extras = require_action(window, "viewExtrasAction");
  extras->trigger();
  CHECK(count_color(grab(*canvas), kMark) == 0);
  QTimer::singleShot(0, guarded([] {
    auto* dialog = find_top_level_dialog(QStringLiteral("viewExtrasOptionsDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* box = dialog->findChild<QCheckBox*>(QStringLiteral("viewExtrasPaintedPixelOutlineCheck"));
    CHECK(box != nullptr && box->isChecked());
    if (box != nullptr) {
      box->setChecked(false);
    }
    QTimer::singleShot(0, dialog, [dialog] { dialog->accept(); });
  }));
  require_action(window, "viewExtrasOptionsAction")->trigger();
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("view/extras/paintedPixelOutline"), true).toBool());
  CHECK(canvas->extra_shown(ViewExtra::PaintedPixelOutline));
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);
  extras->trigger();

  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0U);
}

void ui_painted_pixel_outline_settings_options_and_script() {
  const auto restorers = clear_outline_settings();
  const auto default_color = patchy::ui::painted_pixel_outline_color({});
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* canvas = require_canvas(window);
    CHECK(!canvas->painted_pixel_outline_visible());
    CHECK(canvas->painted_pixel_outline_style() == PaintedPixelOutlineStyle{});
    CHECK(run_script(window, QStringLiteral("console.log('outline=' + patchy.ui.paintedPixelOutline);"
                                            "patchy.ui.paintedPixelOutline = true;"
                                            "console.log('outline now=' + patchy.ui.paintedPixelOutline);")));
    CHECK(backlog_contains(window, QStringLiteral("outline=false")));
    CHECK(backlog_contains(window, QStringLiteral("outline now=true")));
    CHECK(canvas->painted_pixel_outline_visible());
    CHECK(require_action(window, "viewTogglePaintedPixelOutlineAction")->isChecked());
    CHECK(patchy::ui::app_settings().value(QStringLiteral("view/paintedPixelOutline"), false).toBool());

    const auto with_dialog = [&](const std::function<void(QDialog&)>& act) {
      bool seen = false;
      QTimer::singleShot(0, guarded([&] {
        auto* dialog = find_top_level_dialog(QStringLiteral("paintedPixelOutlineOptionsDialog"));
        CHECK(dialog != nullptr);
        if (dialog != nullptr) {
          seen = true;
          act(*dialog);
        }
      }));
      require_action(window, "viewPaintedPixelOutlineOptionsAction")->trigger();
      QApplication::processEvents();
      CHECK(seen);
    };
    const auto width_spin = [](QDialog& dialog) {
      auto* spin = dialog.findChild<QSpinBox*>(QStringLiteral("paintedPixelOutlineWidthSpin"));
      CHECK(spin != nullptr);
      return spin;
    };
    // A change shows at once; Cancel puts the old width back and saves nothing.
    with_dialog([&](QDialog& dialog) {
      if (auto* spin = width_spin(dialog); spin != nullptr) {
        CHECK(spin->value() == patchy::ui::kDefaultPaintedPixelOutlineWidth);
        spin->setValue(7);
        CHECK(canvas->painted_pixel_outline_style().width == 7);
      }
      save_widget_artifact("painted_pixel_outline_options", dialog);
      QTimer::singleShot(0, &dialog, [&dialog] { dialog.reject(); });
    });
    CHECK(canvas->painted_pixel_outline_style() == PaintedPixelOutlineStyle{});
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("view/paintedPixelOutlineWidth")));
    with_dialog([&](QDialog& dialog) {
      if (auto* spin = width_spin(dialog); spin != nullptr) {
        spin->setValue(5);
      }
      QTimer::singleShot(0, &dialog, [&dialog] { dialog.accept(); });
    });
    CHECK(canvas->painted_pixel_outline_style().width == 5);
  }
  patchy::ui::save_painted_pixel_outline_style(PaintedPixelOutlineStyle{kOtherMark, 5});
  {
    patchy::ui::MainWindow window;  // the next start
    show_window(window);
    auto* canvas = require_canvas(window);
    CHECK(canvas->painted_pixel_outline_visible());
    CHECK(require_action(window, "viewTogglePaintedPixelOutlineAction")->isChecked());
    CHECK((canvas->painted_pixel_outline_style() == PaintedPixelOutlineStyle{kOtherMark, 5}));
    // Restore Defaults goes back to the theme's color and the default width.
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("paintedPixelOutlineOptionsDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* buttons = dialog->findChild<QDialogButtonBox*>(QStringLiteral("paintedPixelOutlineButtonBox"));
      CHECK(buttons != nullptr);
      if (buttons != nullptr) {
        buttons->button(QDialogButtonBox::RestoreDefaults)->click();
      }
      QTimer::singleShot(0, dialog, [dialog] { dialog->accept(); });
    }));
    require_action(window, "viewPaintedPixelOutlineOptionsAction")->trigger();
    CHECK(canvas->painted_pixel_outline_style() == PaintedPixelOutlineStyle{});
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("view/paintedPixelOutlineColor")));
    CHECK(patchy::ui::painted_pixel_outline_color(canvas->painted_pixel_outline_style()) == default_color);
  }
}

void ui_painted_pixel_outline_never_reaches_saved_files() {
  const auto restorers = clear_outline_settings();
  patchy::ui::app_settings().setValue(QStringLiteral("view/paintedPixelOutlineColor"), kMark);
  QTemporaryDir folder;
  CHECK(folder.isValid());
  patchy::ui::MainWindow window;
  show_window(window);
  ElementDocument scene;
  window.add_document_session(std::move(scene.document), QStringLiteral("Saved"));
  auto* canvas = require_canvas(window);
  auto* action = require_action(window, "viewTogglePaintedPixelOutlineAction");
  // Every save carries a fresh GUID and time (docs/file-info-save-stamp.md), so the files
  // are compared by what they hold: PNG pixels, alpha included, and every PSD layer.
  const auto write = [&](const QString& name) {
    const auto path = folder.filePath(name);
    CHECK(MainWindowTestAccess::export_document_to_path(window, path, {}));
    return path;
  };
  const auto png_pixels = [](const QString& path) {
    return QImage(path).convertToFormat(QImage::Format_RGBA8888);
  };
  const auto psd_layers = [](const QString& path) {
    QByteArray held;
    const auto document = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(path));
    for (const auto& layer : document.layers()) {
      const auto bounds = layer.bounds();
      held += QByteArray::fromStdString(layer.name()) +
              QByteArray::number(bounds.x) + ',' + QByteArray::number(bounds.y) + ',' +
              QByteArray::number(bounds.width) + ',' + QByteArray::number(bounds.height) + ';';
      const auto data = layer.pixels().data();
      held.append(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
    }
    return held;
  };
  const auto png_off = png_pixels(write(QStringLiteral("off.png")));
  const auto psd_off = psd_layers(write(QStringLiteral("off.psd")));
  const auto composite_off = canvas->current_composite();
  action->trigger();
  CHECK(count_color(grab(*canvas), kMark) > 0);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0U);
  const auto png_on = png_pixels(write(QStringLiteral("on.png")));
  const auto psd_on = psd_layers(write(QStringLiteral("on.psd")));
  CHECK(!png_off.isNull() && png_on == png_off);
  CHECK(qAlpha(png_off.pixel(ElementDocument::kStray)) == 1);  // the stray itself is kept as it is
  CHECK(count_color(png_on.convertToFormat(QImage::Format_RGB32), kMark) == 0);
  CHECK(psd_off.size() > 400 && psd_on == psd_off);
  CHECK(canvas->current_composite() == composite_off);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
}

void ui_painted_pixel_outline_is_off_during_moves_and_image_trace() {
  const auto restorers = clear_outline_settings();
  patchy::ui::app_settings().setValue(QStringLiteral("view/paintedPixelOutline"), true);
  patchy::ui::app_settings().setValue(QStringLiteral("view/paintedPixelOutlineColor"), kMark);
  patchy::ui::MainWindow window;
  show_window(window);
  ElementDocument scene;
  const auto source = scene.dirty;
  window.add_document_session(std::move(scene.document), QStringLiteral("Trace"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  canvas->set_view_zoom_centered(1.0);
  canvas->center_document_in_view();

  // A Move drag hides it and leaves nothing behind; the release shows it at the new place.
  // The stray pixel sets a corner of the layer's box, so its mark must show over the
  // Move tool's transform handle there.
  require_action(window, "toolMoveAction")->trigger();
  QApplication::processEvents();
  CHECK(marks_near(*canvas, grab(*canvas), ElementDocument::kStray) >= 16);
  const auto scans = canvas->render_cache_diagnostics().painted_pixel_scans;
  const auto press = canvas->widget_position_f(QPointF(240.0, 140.0)).toPoint();
  send_mouse(*canvas, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, press + QPoint(-12, 10), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, press + QPoint(-30, 25), Qt::NoButton, Qt::LeftButton);
  CHECK(count_color(grab(*canvas), kMark) == 0);
  send_mouse(*canvas, QEvent::MouseButtonRelease, press + QPoint(-30, 25), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto bounds = std::as_const(MainWindowTestAccess::document(window)).find_layer(source)->bounds();
  CHECK(bounds.x != 0 || bounds.y != 0);
  const auto moved = ElementDocument::kStray + QPoint(bounds.x, bounds.y);
  const auto after_move = grab(*canvas);
  CHECK(marks_near(*canvas, after_move, moved) >= 16);
  CHECK(marks_near(*canvas, after_move, ElementDocument::kStray) == 0);
  CHECK(canvas->render_cache_diagnostics().painted_pixel_scans <= scans + 1);

  // Trace Image to Shapes: nothing is drawn while its dialog is open, and afterwards the
  // source is hidden, so its pixels get no outline even when it is selected again.
  int marks_with_dialog = -1;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("imageTraceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    marks_with_dialog = count_color(grab(*canvas), kMark);
    dialog->reject();
  }));
  require_action(window, "layerTraceImageAction")->trigger();
  QApplication::processEvents();
  CHECK(marks_with_dialog == 0);
  CHECK(marks_near(*canvas, grab(*canvas), moved) >= 16);  // back once it closes
  CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.traceToShapes({noise: 1});")));
  QApplication::processEvents();
  CHECK(!std::as_const(MainWindowTestAccess::document(window)).find_layer(source)->visible());
  MainWindowTestAccess::select_layers(window, {source}, source);
  CHECK(count_color(grab(*canvas), kMark) == 0);
}

// Prints what the outline costs on a large layer (no timing is asserted).
// PATCHY_TEST_PAINTED_PIXELS_WIDTH/HEIGHT set another size.
void ui_painted_pixel_outline_large_layer_timings() {
  const auto size_from = [](const char* name, int fallback) {
    const auto value = qEnvironmentVariableIntValue(name);
    return value > 0 ? value : fallback;
  };
  const int width = size_from("PATCHY_TEST_PAINTED_PIXELS_WIDTH", 5000);
  const int height = size_from("PATCHY_TEST_PAINTED_PIXELS_HEIGHT", 4000);
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  auto pixels = transparent(width, height);
  fill(pixels, QRect(width / 4, height / 4, width / 2, height / 2));
  std::uint32_t state = 99;
  for (int i = 0; i < 4000; ++i) {
    state = state * 1664525U + 1013904223U;
    const auto x = static_cast<int>((state >> 8U) % static_cast<std::uint32_t>(width));
    state = state * 1664525U + 1013904223U;
    set_pixel(pixels, x, static_cast<int>((state >> 8U) % static_cast<std::uint32_t>(height)), 1);
  }
  const auto id = document.add_pixel_layer("Large", std::move(pixels)).id();
  document.set_active_layer(id);
  CanvasWidget canvas;
  canvas.resize(1900, 1000);
  canvas.set_document(&document);
  canvas.show();
  canvas.fit_to_view();
  (void)grab(canvas);
  const auto paint_ms = [&canvas] {
    QImage target(canvas.size() * canvas.devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
    target.setDevicePixelRatio(canvas.devicePixelRatioF());
    QElapsedTimer timer;
    timer.start();
    canvas.render(&target);
    return static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
  };
  const auto median = [](std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
  };
  const auto repeated = [&](auto&& before) {
    std::vector<double> values;
    for (int i = 0; i < 9; ++i) {
      before(i);
      values.push_back(paint_ms());
    }
    return median(std::move(values));
  };
  const auto nothing = [](int) {};
  const auto pan = [&](int i) {
    canvas.center_view_on_document_point(QPointF(width / 2.0 + 10 * (i % 3), height / 2.0 + 7 * (i % 2)));
  };
  std::printf("  note: %dx%d layer, %dx%d view\n", width, height, canvas.width(), canvas.height());
  for (const double zoom : {canvas.view_zoom(), 1.0}) {
    canvas.set_painted_pixel_outline_visible(false);
    canvas.set_view_zoom_centered(zoom);
    (void)grab(canvas);
    const auto off = repeated(nothing);
    const auto off_pan = repeated(pan);
    show_outline(canvas);
    canvas.set_view_zoom_centered(zoom);
    const auto first = paint_ms();
    const auto scans = canvas.render_cache_diagnostics().painted_pixel_scans;
    const auto frames = canvas.render_cache_diagnostics().painted_pixel_frames;
    const auto on = repeated(nothing);
    CHECK(canvas.render_cache_diagnostics().painted_pixel_scans == scans);
    CHECK(canvas.render_cache_diagnostics().painted_pixel_frames == frames);
    const auto on_pan = repeated(pan);
    CHECK(canvas.render_cache_diagnostics().painted_pixel_scans == scans);
    std::printf("  note: zoom %.3f: repaint off %.1f ms, on %.1f ms; pan frame off %.1f ms, on %.1f ms; "
                "first paint with the scan %.1f ms\n",
                zoom, off, on, off_pan, on_pan, first);
  }
  std::fflush(stdout);
}

}  // namespace

std::vector<patchy::test::TestCase> painted_pixel_outline_tests() {
  return {
      {"ui_painted_pixel_outline_marks_lone_faint_pixels_at_any_zoom_and_angle",
       ui_painted_pixel_outline_marks_lone_faint_pixels_at_any_zoom_and_angle},
      {"ui_painted_pixel_outline_rings_the_pixel_when_zoomed_in",
       ui_painted_pixel_outline_rings_the_pixel_when_zoomed_in},
      {"ui_painted_pixel_outline_sees_16_bit_alpha_below_one_8_bit_step",
       ui_painted_pixel_outline_sees_16_bit_alpha_below_one_8_bit_step},
      {"ui_painted_pixel_outline_repaints_reuse_its_caches", ui_painted_pixel_outline_repaints_reuse_its_caches},
      {"ui_painted_pixel_outline_follows_what_the_layer_shows",
       ui_painted_pixel_outline_follows_what_the_layer_shows},
      {"ui_painted_pixel_outline_updates_after_a_stroke_and_undo",
       ui_painted_pixel_outline_updates_after_a_stroke_and_undo},
      {"ui_painted_pixel_outline_follows_layers_documents_and_extras",
       ui_painted_pixel_outline_follows_layers_documents_and_extras},
      {"ui_painted_pixel_outline_settings_options_and_script", ui_painted_pixel_outline_settings_options_and_script},
      {"ui_painted_pixel_outline_never_reaches_saved_files", ui_painted_pixel_outline_never_reaches_saved_files},
      {"ui_painted_pixel_outline_is_off_during_moves_and_image_trace",
       ui_painted_pixel_outline_is_off_during_moves_and_image_trace},
      {"ui_painted_pixel_outline_large_layer_timings", ui_painted_pixel_outline_large_layer_timings},
  };
}
