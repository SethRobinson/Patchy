// Edit > Transform > Reset Rotation and Skew (docs/free-transform-reset.md): text layers and
// Smart Objects stand upright again from their stored transform, drawn from the text or the
// contents. Photoshop's own upright layers are the reference (scripts/dev/capture-reset-transform.ps1).
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "core/smart_filter.hpp"
#include "core/smart_object.hpp"
#include "core/text_warp.hpp"
#include "core/vector_shape.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMenu>
#include <QPainter>
#include <QPolygonF>
#include <QRect>
#include <QRegion>
#include <QStatusBar>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using Access = patchy::ui::MainWindowTestAccess;

constexpr const char* kFixture = "photoshop-reset-transform.psd";

std::optional<patchy::LayerAffineTransform> text_transform(const patchy::Layer& layer) {
  for (const auto* key : {patchy::kLayerMetadataTextTransform, patchy::kLayerMetadataPsdTextTransform}) {
    if (const auto found = layer.metadata().find(key); found != layer.metadata().end()) {
      return patchy::parse_layer_affine_transform(found->second);
    }
  }
  return std::nullopt;
}

bool upright(const patchy::Layer& layer, double scale_x, double scale_y) {
  const auto transform = text_transform(layer);
  return transform.has_value() && std::abs((*transform)[0] - scale_x) < 1e-4 && std::abs((*transform)[1]) < 1e-9 &&
         std::abs((*transform)[2]) < 1e-9 && std::abs((*transform)[3] - scale_y) < 1e-4;
}

// The layer's visible pixels in the document.
QRectF ink_rect(const patchy::Layer& layer) {
  const auto ink = patchy::visible_alpha_local_bounds(layer.pixels());
  if (!ink.has_value()) {
    return {};
  }
  return QRectF(layer.bounds().x + ink->x, layer.bounds().y + ink->y, ink->width, ink->height);
}

void print_rects(const char* label, const QRectF& actual, const QRectF& expected) {
  std::printf("  [%s] ink %.1f,%.1f %.1fx%.1f, expected %.1f,%.1f %.1fx%.1f\n", label, actual.x(), actual.y(),
              actual.width(), actual.height(), expected.x(), expected.y(), expected.width(), expected.height());
}

bool rects_close(const QRectF& actual, const QRectF& expected, double tolerance) {
  return std::abs(actual.left() - expected.left()) <= tolerance && std::abs(actual.top() - expected.top()) <= tolerance &&
         std::abs(actual.right() - expected.right()) <= tolerance &&
         std::abs(actual.bottom() - expected.bottom()) <= tolerance;
}

const patchy::Layer* find_named(const std::vector<patchy::Layer>& layers, const char* name) {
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

const patchy::Layer& require_layer(patchy::ui::MainWindow& window, const char* name) {
  const auto* layer = find_named(std::as_const(Access::document(window)).layers(), name);
  if (layer == nullptr) {
    std::printf("  no layer named %s\n", name);
  }
  CHECK(layer != nullptr);
  return *layer;
}

void select(patchy::ui::MainWindow& window, const std::vector<const char*>& names) {
  std::vector<patchy::LayerId> ids;
  for (const auto* name : names) {
    ids.push_back(require_layer(window, name).id());
  }
  Access::select_layers(window, ids, ids.back());
  QApplication::processEvents();
}

QAction* reset_action(patchy::ui::MainWindow& window) {
  return require_action(window, "editResetRotationSkewAction");
}

void reset_selected(patchy::ui::MainWindow& window) {
  CHECK(reset_action(window)->isEnabled());
  reset_action(window)->trigger();
  QApplication::processEvents();
}

void undo(patchy::ui::MainWindow& window) {
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
}

void open_fixture(patchy::ui::MainWindow& window) {
  show_window_empty(window);
  window.add_document_session(
      patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path(kFixture)),
      QStringLiteral("Reset transform"));
  QApplication::processEvents();
}

// An empty white document for script-made layers.
void open_blank(patchy::ui::MainWindow& window, int width = 640, int height = 480) {
  show_window_empty(window);
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paper",
                           solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  window.add_document_session(std::move(document), QStringLiteral("Reset transform"));
  QApplication::processEvents();
}

std::array<double, 8> placed_quad(const patchy::Layer& layer) {
  const auto placement = patchy::smart_object_placement_from_layer(layer);
  CHECK(placement.has_value());
  return placement.has_value() ? patchy::smart_object_render_quad(*placement) : std::array<double, 8>{};
}

bool quads_close(const std::array<double, 8>& left, const std::array<double, 8>& right, double tolerance) {
  for (std::size_t index = 0; index < left.size(); ++index) {
    if (std::abs(left[index] - right[index]) > tolerance) {
      std::printf("  quad corner value %zu: %.4f, expected %.4f\n", index, left[index], right[index]);
      return false;
    }
  }
  return true;
}

patchy::Document save_and_reopen(patchy::ui::MainWindow& window, const char* artifact) {
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(std::as_const(Access::document(window)));
  ensure_artifact_dir();
  std::ofstream out(std::string("test-artifacts/") + artifact, std::ios::binary);
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return patchy::psd::DocumentIo::read(bytes);
}

// ---- Inside an open Free Transform (docs/free-transform-reset.md, "Inside a Free Transform")

patchy::ui::CanvasWidget& open_box(patchy::ui::MainWindow& window) {
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  auto& canvas = *require_canvas(window);
  CHECK(canvas.free_transform_active());
  return canvas;
}

void press(patchy::ui::MainWindow& window, int key) {
  send_key(*require_canvas(window), key);
  QApplication::processEvents();
  CHECK(!require_canvas(window)->free_transform_active());
}

QRectF box_rect(const patchy::ui::CanvasWidget& canvas) {
  const auto quad = canvas.free_transform_quad();
  return QPolygonF({quad[0], quad[1], quad[2], quad[3]}).boundingRect();
}

// The box's sides run along the canvas, and the options bar says so.
bool box_upright(const patchy::ui::CanvasWidget& canvas, double width_percent, double height_percent,
                 double tolerance = 0.01) {
  const auto quad = canvas.free_transform_quad();
  const auto state = canvas.transform_controls_state();
  const bool level = std::abs(quad[0].y() - quad[1].y()) < 1e-6 && std::abs(quad[2].y() - quad[3].y()) < 1e-6 &&
                     std::abs(quad[0].x() - quad[3].x()) < 1e-6 && std::abs(quad[1].x() - quad[2].x()) < 1e-6;
  const bool shown = state.has_value() && state->rotation_degrees == 0.0 &&
                     std::abs(state->scale_x_percent - width_percent) <= tolerance &&
                     std::abs(state->scale_y_percent - height_percent) <= tolerance;
  if (!level || !shown) {
    std::printf("  box %.3f,%.3f %.3f,%.3f %.3f,%.3f %.3f,%.3f shows %.3f x %.3f at %.3f\n", quad[0].x(), quad[0].y(),
                quad[1].x(), quad[1].y(), quad[2].x(), quad[2].y(), quad[3].x(), quad[3].y(),
                state.has_value() ? state->scale_x_percent : 0.0, state.has_value() ? state->scale_y_percent : 0.0,
                state.has_value() ? state->rotation_degrees : 0.0);
  }
  return level && shown;
}

void set_box(patchy::ui::CanvasWidget& canvas, QPointF travel, double width, double height, double degrees) {
  const auto state = canvas.transform_controls_state();
  CHECK(state.has_value());
  CHECK(canvas.set_transform_controls_state(state->reference_position + travel, width, height, degrees));
}

bool same_pixels(const patchy::PixelBuffer& left, const patchy::PixelBuffer& right) {
  return left.width() == right.width() && left.height() == right.height() &&
         std::ranges::equal(left.data(), right.data());
}

bool same_layer(const patchy::Layer& left, const patchy::Layer& right) {
  const bool masks = left.mask().has_value() == right.mask().has_value() &&
                     (!left.mask().has_value() || (left.mask()->bounds == right.mask()->bounds &&
                                                   same_pixels(left.mask()->pixels, right.mask()->pixels)));
  const bool same = left.bounds() == right.bounds() && left.metadata() == right.metadata() && masks &&
                    same_pixels(left.pixels(), right.pixels());
  if (!same) {
    std::printf("  [%s] bounds %d, metadata %d, masks %d, pixels %d\n", left.name().c_str(),
                left.bounds() == right.bounds(), left.metadata() == right.metadata(), masks,
                same_pixels(left.pixels(), right.pixels()));
  }
  return same;
}

// The document as the canvas shows it, without the box.
QImage grab_document(patchy::ui::MainWindow& window) {
  auto& canvas = *require_canvas(window);
  const bool shown = canvas.extras_visible();
  canvas.set_extras_visible(false);
  QApplication::processEvents();
  auto image = canvas.grab().toImage().convertToFormat(QImage::Format_RGB32);
  canvas.set_extras_visible(shown);
  return image;
}

// Pixels of two canvas pictures that clearly differ.
int differing_pixels(const QImage& left, const QImage& right, int threshold = 40) {
  CHECK(left.size() == right.size());
  int count = 0;
  for (int y = 0; y < left.height(); ++y) {
    for (int x = 0; x < left.width(); ++x) {
      const auto a = left.pixel(x, y);
      const auto b = right.pixel(x, y);
      count += std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                         std::abs(qBlue(a) - qBlue(b))}) > threshold;
    }
  }
  return count;
}

struct PhotoshopTextCase {
  const char* name;
  double scale_x;
  double scale_y;
  double tolerance;  // of each ink edge against Photoshop's own upright raster
};

// Every imported kind of type lands where Photoshop's upright original is: the size it had, about
// the center it was turned about, drawn from its text in one undo step.
void ui_reset_transform_stands_photoshop_type_upright() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  open_fixture(window);
  save_image_artifact("ui_reset_transform_photoshop_before", require_canvas(window)->grab().toImage());
  const std::vector<PhotoshopTextCase> cases{
      {"point turned", 1.0, 1.0, 2.0},   {"point slanted", 1.0, 1.0, 2.0}, {"point both", 1.0, 1.0, 2.0},
      {"point scaled", 1.5, 1.5, 2.5},   {"point mirrored", -1.0, 1.0, 2.0}, {"box turned", 1.0, 1.0, 2.5},
      {"vertical turned", 1.0, 1.0, 2.5}, {"warped turned", 1.0, 1.0, 3.0}};
  std::vector<const char*> failed;
  for (const auto& entry : cases) {
    select(window, {entry.name});
    const auto before = require_layer(window, entry.name);
    const auto depth = Access::active_session_undo_depth(window);
    reset_selected(window);
    const auto& after = require_layer(window, entry.name);
    CHECK(Access::active_session_undo_depth(window) == depth + 1);
    CHECK(patchy::layer_is_text(after));
    CHECK(after.metadata().at(patchy::kLayerMetadataText) == before.metadata().at(patchy::kLayerMetadataText));
    CHECK(after.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
    const auto reference_name = std::string(entry.name) + " (upright)";
    const auto reference = ink_rect(require_layer(window, reference_name.c_str()));
    // The reference is drawn at 100%; a scaled layer keeps its size about the same center.
    const auto size = QSizeF(reference.width() * std::abs(entry.scale_x), reference.height() * std::abs(entry.scale_y));
    const QRectF expected(reference.center() - QPointF(size.width() / 2.0, size.height() / 2.0), size);
    print_rects(entry.name, ink_rect(after), expected);
    if (!upright(after, entry.scale_x, entry.scale_y) || !rects_close(ink_rect(after), expected, entry.tolerance)) {
      const auto transform = text_transform(after);
      std::printf("  [%s] transform %s\n", entry.name,
                  transform.has_value() ? patchy::serialize_layer_affine_transform(*transform).c_str() : "none");
      failed.push_back(entry.name);
    }
    CHECK(!reset_action(window)->isEnabled());  // nothing left to reset

    undo(window);
    const auto& restored = require_layer(window, entry.name);
    CHECK(restored.metadata() == before.metadata());
    CHECK(restored.bounds() == before.bounds());
    CHECK(reset_action(window)->isEnabled());
    reset_selected(window);
  }
  save_image_artifact("ui_reset_transform_photoshop_after", require_canvas(window)->grab().toImage());
  CHECK(failed.empty());

  // Saved and opened again, every layer is still upright.
  const auto reread = save_and_reopen(window, "reset_transform_photoshop_type.psd");
  // Photoshop compares a warped layer's box with its own layout on open, so it stays the file's.
  const auto* saved_warped = layer_named(reread, "warped turned");
  CHECK(saved_warped != nullptr);
  if (saved_warped != nullptr) {
    const auto saved = patchy::text_warp_from_layer(*saved_warped);
    const auto original = patchy::text_warp_from_layer(require_layer(window, "warped turned (upright)"));
    CHECK(saved.has_value() && original.has_value());
    CHECK(std::abs(saved->bounds_left - original->bounds_left) < 0.01 &&
          std::abs(saved->bounds_top - original->bounds_top) < 0.01 &&
          std::abs(saved->bounds_right - original->bounds_right) < 0.01 &&
          std::abs(saved->bounds_bottom - original->bounds_bottom) < 0.01);
  }
  for (const auto& entry : cases) {
    const auto* layer = layer_named(reread, entry.name);
    CHECK(layer != nullptr);
    if (layer != nullptr && !upright(*layer, entry.scale_x, entry.scale_y)) {
      const auto transform = text_transform(*layer);
      std::printf("  [%s] reopened with %s\n", entry.name,
                  transform.has_value() ? patchy::serialize_layer_affine_transform(*transform).c_str() : "none");
      CHECK(false);
    }
  }
}

// The embedded Smart Objects stand on their quad's center at their placed size, drawn from the
// contents: the picture's own colors and edges, with its Smart Filter still live on top.
void ui_reset_transform_stands_photoshop_smart_objects_upright() {
  patchy::ui::MainWindow window;
  open_fixture(window);
  for (const auto* name : {"smart turned", "smart filtered"}) {
    select(window, {name});
    const auto before = require_layer(window, name);
    const auto expected = placed_quad(require_layer(window, (std::string(name) + " (upright)").c_str()));
    const auto depth = Access::active_session_undo_depth(window);
    reset_selected(window);
    const auto& after = require_layer(window, name);
    CHECK(Access::active_session_undo_depth(window) == depth + 1);
    CHECK(quads_close(placed_quad(after), expected, 1.01));
    const auto quad = placed_quad(after);
    CHECK(std::abs(quad[2] - quad[0] - 160.0) < 1e-6 && std::abs(quad[7] - quad[1] - 90.0) < 1e-6);
    CHECK(quad[1] == quad[3] && quad[0] == quad[6]);
    CHECK(patchy::smart_object_lock_reason(after).empty());
    CHECK((after.smart_filter_stack() != nullptr) == (before.smart_filter_stack() != nullptr));
    if (after.smart_filter_stack() == nullptr) {
      CHECK(after.bounds() == (patchy::Rect{static_cast<int>(quad[0]), static_cast<int>(quad[1]), 160, 90}));
      // Sharp from the contents: the source's own pixels, corner to corner.
      const auto corner = after.pixels().pixel(0, 0);
      const auto mark = after.pixels().pixel(12, 10);
      const auto beside = after.pixels().pixel(11, 10);
      CHECK(corner[0] == 47 && corner[1] == 111 && corner[2] == 180 && corner[3] == 255);
      CHECK(mark[0] == 242 && mark[1] == 162 && mark[2] == 60);
      CHECK(beside[0] == 47 && beside[1] == 111 && beside[2] == 180);
    } else {
      CHECK(after.bounds().width > 160 && after.bounds().height > 90);  // the blur's spread
      CHECK(std::abs(ink_rect(after).center().x() - (quad[0] + 80.0)) <= 1.0);
      CHECK(std::abs(ink_rect(after).center().y() - (quad[1] + 45.0)) <= 1.0);
    }
    undo(window);
    CHECK(quads_close(placed_quad(require_layer(window, name)), placed_quad(before), 1e-9));
    CHECK(require_layer(window, name).bounds() == before.bounds());
    reset_selected(window);
  }
  const auto reread = save_and_reopen(window, "reset_transform_photoshop_smart_objects.psd");
  for (const auto* name : {"smart turned", "smart filtered"}) {
    const auto* layer = layer_named(reread, name);
    CHECK(layer != nullptr);
    if (layer != nullptr) {
      CHECK(quads_close(placed_quad(*layer), placed_quad(require_layer(window, name)), 1e-6));
    }
  }
}

// Type made in Patchy, turned, slanted or mirrored, comes back pixel for pixel.
void ui_reset_transform_restores_patchy_type() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  patchy::ui::MainWindow window;
  open_blank(window);
  const auto family = visual_test_font().family();
  struct Turn {
    const char* name;
    double degrees;
    double slant;  // tangent
    double flip;
    double expected_flip;
  };
  const std::vector<Turn> turns{{"turned", 30.0, 0.0, 1.0, 1.0},
                                {"slanted", 0.0, 0.25, 1.0, 1.0},
                                {"slanted then turned", -40.0, 0.3, 1.0, 1.0},
                                {"upside down", 180.0, 0.0, 1.0, 1.0},
                                {"mirrored and turned", 25.0, 0.0, -1.0, -1.0}};
  const std::vector<std::pair<const char*, QString>> kinds{
      {"point", QStringLiteral("doc.addTextLayer('Hanging', {font: '%1', size: 44, x: 220, y: 200})")},
      {"box", QStringLiteral("doc.addTextLayer('A paragraph in its own box keeps every line where it broke.', "
                             "{font: '%1', size: 24, x: 180, y: 140, box: {width: 260, height: 150}})")},
      {"vertical", QStringLiteral("doc.addTextLayer('ABCD', "
                                  "{font: '%1', size: 36, x: 320, y: 140, orientation: 'vertical'})")}};
  for (const auto& [kind, make] : kinds) {
    for (const auto& turn : turns) {
      const auto script = QStringLiteral("var doc = app.activeDocument; var text = %1; text.name = 'Type';")
                              .arg(make.arg(family));
      CHECK(run_script(window, script));
      QApplication::processEvents();
      const auto original = require_layer(window, "Type");
      const auto original_ink = ink_rect(original);
      // size (a flip), then the slant, then the turn, about the layer's own center.
      const auto bounds = original.bounds();
      const double cx = bounds.x + bounds.width / 2.0;
      const double cy = bounds.y + bounds.height / 2.0;
      const double c = std::cos(turn.degrees * 3.14159265358979323846 / 180.0);
      const double s = std::sin(turn.degrees * 3.14159265358979323846 / 180.0);
      const double a = c * turn.flip, b = s * turn.flip, d = turn.slant * c - s, e = turn.slant * s + c;
      CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.transform({matrix: [%1, %2, %3, %4, %5, %6]});")
                                   .arg(a, 0, 'g', 17)
                                   .arg(b, 0, 'g', 17)
                                   .arg(d, 0, 'g', 17)
                                   .arg(e, 0, 'g', 17)
                                   .arg(cx - a * cx - d * cy, 0, 'g', 17)
                                   .arg(cy - b * cx - e * cy, 0, 'g', 17)));
      QApplication::processEvents();
      select(window, {"Type"});
      CHECK(!upright(require_layer(window, "Type"), turn.expected_flip, 1.0));
      reset_selected(window);
      const auto& after = require_layer(window, "Type");
      const auto label = std::string(kind) + " " + turn.name;
      CHECK(upright(after, turn.expected_flip, 1.0));
      // To the pixel; a mirrored one stays mirrored about the layer's center.
      const auto expected = turn.flip < 0.0 ? QRectF(2.0 * cx - original_ink.right(), original_ink.top(),
                                                     original_ink.width(), original_ink.height())
                                            : original_ink;
      print_rects(label.c_str(), ink_rect(after), expected);
      CHECK(rects_close(ink_rect(after), expected, turn.flip < 0.0 ? 1.01 : 0.0));
      CHECK(turn.flip < 0.0 || after.bounds() == original.bounds());
      const auto reread = save_and_reopen(window, "reset_transform_patchy_type.psd");
      const auto* saved = layer_named(reread, "Type");
      // The PSD writer stores Patchy's vertical point type without its flip or turn.
      const double saved_flip = std::string(kind) == "vertical" ? 1.0 : turn.expected_flip;
      CHECK(saved != nullptr && upright(*saved, saved_flip, 1.0));
      CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.remove();")));
      QApplication::processEvents();
    }
  }
}

// Type Patchy saved while it was turned, opened again: the reset agrees with the one on the
// layer that was never saved.
void ui_reset_transform_after_saving_turned_type() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  const auto family = visual_test_font().family();
  for (const auto* options : {"box: {width: 260, height: 150}", "align: 'center'", "align: 'left'", "align: 'right'"}) {
    patchy::ui::MainWindow window;
    open_blank(window);
    CHECK(run_script(window, QStringLiteral("var text = app.activeDocument.addTextLayer("
                                            "'Every line of it stays', {font: '%1', size: 30, x: 180, y: 160, %2});"
                                            "text.name = 'Type';"
                                            "text.transform({matrix: [0.94, 0.342, -0.342, 0.94, 80, -60]});")
                                 .arg(family, QLatin1String(options))));
    QApplication::processEvents();
    auto reread = save_and_reopen(window, "reset_transform_turned_type.psd");
    select(window, {"Type"});
    reset_selected(window);
    const auto expected = ink_rect(require_layer(window, "Type"));

    patchy::ui::MainWindow second;
    show_window_empty(second);
    second.add_document_session(std::move(reread), QStringLiteral("Reopened"));
    QApplication::processEvents();
    select(second, {"Type"});
    reset_selected(second);
    print_rects(options, ink_rect(require_layer(second, "Type")), expected);
    CHECK(rects_close(ink_rect(require_layer(second, "Type")), expected, 2.01));
    undo(second);

    // Sized in the box that stood it upright: the letters stay under it, whatever the glyph box
    // in the file says.
    auto& canvas = open_box(second);
    reset_selected(second);
    set_box(canvas, {}, 120.0, 120.0, 0.0);
    const auto center = box_rect(canvas).center();
    press(second, Qt::Key_Return);
    const auto sized = ink_rect(require_layer(second, "Type"));
    const QRectF grown(center - QPointF(expected.width(), expected.height()) * 0.6, expected.size() * 1.2);
    print_rects("sized", sized, grown);
    CHECK(std::abs(sized.width() - grown.width()) <= 4.0 && std::abs(sized.height() - grown.height()) <= 4.0);
    if (QLatin1String(options).startsWith(QLatin1String("align"))) {
      CHECK(rects_close(sized, grown, 5.0));
    }
  }
}

// On for turned text and Smart Objects, off for everything else, and off while a transform is
// pending; Edit > Transform and its canvas copy both hold the command, under Warp.
void ui_reset_transform_command_state_and_place() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  patchy::ui::MainWindow window;
  open_blank(window);
  auto* canvas = require_canvas(window);
  auto* action = reset_action(window);
  CHECK(action->menuRole() == QAction::NoRole && action->shortcut().isEmpty());
  CHECK(require_hotkey_action(window, QStringLiteral("edit.reset_rotation_skew")) == action);
  for (const auto* name : {"editTransformMenu", "canvasTransformMenu"}) {
    const auto* menu = window.findChild<QMenu*>(QLatin1String(name));
    CHECK(menu != nullptr);
    if (menu != nullptr) {
      const auto actions = menu->actions();
      CHECK(actions.size() >= 3 && actions.back() == action && actions[actions.size() - 2]->isSeparator());
      CHECK(actions[actions.size() - 3]->objectName() == QStringLiteral("editWarpTransformAction"));
    }
  }

  CHECK(!action->isEnabled());  // a pixel layer
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var text = doc.addTextLayer("Upright", {size: 40, x: 60, y: 90});
    text.name = "Text";
  )JS")));
  QApplication::processEvents();
  CHECK(!action->isEnabled());  // upright text
  CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.transform({matrix: [1, 0, 0.25, 1, 0, 0]});")));
  QApplication::processEvents();
  CHECK(action->isEnabled());

  // An open Free Transform keeps it on, for its box; a Warp has none to stand upright.
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  CHECK(action->isEnabled());
  CHECK(Access::transform_session_context_actions(window).contains(action));
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  CHECK(action->isEnabled());

  auto& document = Access::document(window);
  auto* text = document.find_layer(require_layer(window, "Text").id());
  patchy::set_layer_locks_position(*text, true);
  Access::refresh_layer_ui(window);
  CHECK(!action->isEnabled());
  patchy::set_layer_locks_position(*text, false);
  Access::refresh_layer_ui(window);
  CHECK(action->isEnabled());

  // A shape layer, turned or not, keeps the command off.
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    doc.addShape("Shape", {type: "rectangle", x: 300, y: 100, width: 120, height: 60});
    doc.activeLayer.transform({matrix: [0.8, 0.6, -0.6, 0.8, 100, -150]});
  )JS")));
  QApplication::processEvents();
  const auto shape_id = std::as_const(document).active_layer_id();
  CHECK(shape_id.has_value() && patchy::layer_is_vector_shape(*std::as_const(document).find_layer(*shape_id)));
  CHECK(!action->isEnabled());

  // An upright Smart Object, then the same one turned.
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Tile",
                                   solid_pixels(90, 50, patchy::PixelFormat::rgba8(), QColor(200, 40, 40))));
  Access::refresh_layer_ui(window);
  select(window, {"Tile"});
  CHECK(!action->isEnabled());
  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();
  const auto smart_id = std::as_const(document).active_layer_id();
  CHECK(smart_id.has_value() && patchy::layer_is_smart_object(*std::as_const(document).find_layer(*smart_id)));
  CHECK(!action->isEnabled());
  CHECK(run_script(window, QStringLiteral(
      "app.activeDocument.activeLayer.transform({matrix: [0.8, 0.6, -0.6, 0.8, 200, 200]});")));
  QApplication::processEvents();
  CHECK(action->isEnabled());

  // In perspective the turn cannot be told from the distortion: said, and nothing changed.
  CHECK(run_script(window, QStringLiteral(
      "app.activeDocument.activeLayer.transform({quad: [[200, 200], [320, 190], [300, 300], [210, 280]]});")));
  QApplication::processEvents();
  const auto distorted = placed_quad(*std::as_const(document).find_layer(*smart_id));
  const auto depth = Access::active_session_undo_depth(window);
  reset_selected(window);
  CHECK(Access::active_session_undo_depth(window) == depth);
  CHECK(quads_close(placed_quad(*std::as_const(document).find_layer(*smart_id)), distorted, 0.0));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("distorted")));
}

// Several layers, one of them in a selected folder: one undo step, each about its own center;
// the pixel layer beside them stays. A linked mask follows its layer, an unlinked one does not.
void ui_reset_transform_takes_every_selected_layer() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  patchy::ui::MainWindow window;
  open_fixture(window);
  auto& document = Access::document(window);
  auto* point = document.find_layer(require_layer(window, "point turned").id());
  auto* smart = document.find_layer(require_layer(window, "smart turned").id());
  const auto add_mask = [](patchy::Layer& layer, bool linked) {
    // Hides everything but a block at the top left of the layer.
    patchy::LayerMask mask;
    mask.bounds = patchy::Rect{layer.bounds().x, layer.bounds().y, 60, 40};
    mask.pixels = patchy::PixelBuffer(60, 40, patchy::PixelFormat::gray8());
    mask.pixels.clear(255);
    mask.default_color = 0;
    layer.set_mask(std::move(mask));
    patchy::set_layer_mask_linked(layer, linked);
  };
  add_mask(*point, true);
  add_mask(*smart, false);
  const auto unlinked_mask = std::as_const(*smart).mask()->bounds;
  const auto linked_mask = std::as_const(*point).mask()->bounds;

  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  auto boxed = *layer_named(std::as_const(document), "box turned");
  patchy::Layer child = boxed;
  document.remove_layer(boxed.id());
  folder.add_child(std::move(child));
  document.add_layer(std::move(folder));
  auto& pixels = document.add_layer(
      patchy::Layer(document.allocate_layer_id(), "Pixels",
                    solid_pixels(30, 30, patchy::PixelFormat::rgba8(), QColor(10, 20, 30))));
  const auto pixel_revision = std::as_const(pixels).pixel_revision();
  Access::refresh_layer_ui(window);

  select(window, {"point turned", "smart turned", "Folder", "Pixels"});
  const auto depth = Access::active_session_undo_depth(window);
  reset_selected(window);
  CHECK(Access::active_session_undo_depth(window) == depth + 1);
  CHECK(upright(require_layer(window, "point turned"), 1.0, 1.0));
  CHECK(upright(require_layer(window, "box turned"), 1.0, 1.0));
  const auto quad = placed_quad(require_layer(window, "smart turned"));
  CHECK(quad[1] == quad[3] && quad[0] == quad[6]);
  CHECK(require_layer(window, "Pixels").pixel_revision() == pixel_revision);
  for (const auto* name : {"point turned", "smart turned"}) {
    const auto reference = ink_rect(require_layer(window, (std::string(name) + " (upright)").c_str()));
    CHECK(std::abs(ink_rect(require_layer(window, name)).center().x() - reference.center().x()) <= 2.0);
    CHECK(std::abs(ink_rect(require_layer(window, name)).center().y() - reference.center().y()) <= 2.0);
  }
  CHECK(require_layer(window, "smart turned").mask()->bounds == unlinked_mask);
  const auto followed = require_layer(window, "point turned").mask()->bounds;
  CHECK(!(followed == linked_mask));
  // 60 x 40 turned back by 25 degrees.
  CHECK(std::abs(followed.width - 71) <= 2 && std::abs(followed.height - 62) <= 2);
  CHECK(!reset_action(window)->isEnabled());
  CHECK(Access::selected_layer_ids(window).size() == 4U);  // the same rows stay selected
  undo(window);
  CHECK(!upright(require_layer(window, "point turned"), 1.0, 1.0));
  CHECK(!upright(require_layer(window, "box turned"), 1.0, 1.0));
  CHECK(require_layer(window, "point turned").mask()->bounds == linked_mask);
}

// Type whose font is not installed keeps its letters: the saved pixels turn back.
void ui_reset_transform_keeps_missing_font_pixels() {
  patchy::ui::MainWindow window;
  open_fixture(window);
  auto& document = Access::document(window);
  auto* layer = document.find_layer(require_layer(window, "point turned").id());
  for (const auto* key : {patchy::kLayerMetadataTextFont, patchy::kLayerMetadataTextRuns}) {
    auto& value = layer->metadata()[key];
    for (auto at = value.find("Arial"); at != std::string::npos; at = value.find("Arial", at + 8)) {
      value.replace(at, 5, "NoSuchFont");
    }
  }
  select(window, {"point turned"});
  reset_selected(window);
  const auto& after = require_layer(window, "point turned");
  CHECK(upright(after, 1.0, 1.0));
  CHECK(after.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "psd_raster_preview");
  const auto reference = ink_rect(require_layer(window, "point turned (upright)"));
  print_rects("missing font", ink_rect(after), reference);
  CHECK(rects_close(ink_rect(after), reference, 3.5));
  const auto expected = after;
  undo(window);
  open_box(window);
  reset_selected(window);
  press(window, Qt::Key_Return);
  CHECK(same_layer(require_layer(window, "point turned"), expected));
}

// A linked Smart Object is drawn from its file; without the file it stays as it was, by name.
void ui_reset_transform_linked_smart_object() {
  patchy::ui::MainWindow window;
  open_blank(window);
  ensure_artifact_dir();
  const auto path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("reset_transform_link.png"));
  QImage picture(80, 40, QImage::Format_RGB32);
  picture.setDotsPerMeterX(2835);
  picture.setDotsPerMeterY(2835);
  picture.fill(QColor(20, 160, 60));
  CHECK(picture.save(path));
  Access::place_linked_file_with_path(window, path);
  QApplication::processEvents();
  auto& document = Access::document(window);
  const auto id = std::as_const(document).active_layer_id();
  CHECK(id.has_value());
  const auto linked = [&]() -> const patchy::Layer& { return *std::as_const(document).find_layer(*id); };
  CHECK(patchy::smart_object_lock_reason(linked()) == "external");
  CHECK(!reset_action(window)->isEnabled());
  const auto original = placed_quad(linked());
  const auto original_ink = ink_rect(linked());

  auto placement = *patchy::smart_object_placement_from_layer(linked());
  const double cx = (original[0] + original[4]) / 2.0;
  const double cy = (original[1] + original[5]) / 2.0;
  for (std::size_t corner = 0; corner < 8U; corner += 2U) {
    const double x = original[corner] - cx;
    const double y = original[corner + 1U] - cy;
    placement.transform[corner] = cx + 0.8 * x - 0.6 * y;
    placement.transform[corner + 1U] = cy + 0.6 * x + 0.8 * y;
  }
  patchy::store_smart_object_placement(*document.find_layer(*id), placement);
  Access::refresh_layer_ui(window);

  const auto away = path + QStringLiteral(".away");
  QFile::remove(away);
  CHECK(QFile::rename(path, away));
  const auto depth = Access::active_session_undo_depth(window);
  reset_selected(window);
  CHECK(Access::active_session_undo_depth(window) == depth);
  CHECK(quads_close(placed_quad(linked()), placement.transform, 1e-9));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("reset_transform_link.png")));

  CHECK(QFile::rename(away, path));
  reset_selected(window);
  CHECK(Access::active_session_undo_depth(window) == depth + 1);
  CHECK(quads_close(placed_quad(linked()), original, 1.0));
  print_rects("linked", ink_rect(linked()), original_ink);
  CHECK(rects_close(ink_rect(linked()), original_ink, 1.01));

  // The same in an open box. The file can go missing before the reset or before Apply.
  const auto expected = linked();
  undo(window);
  auto& canvas = open_box(window);
  CHECK(QFile::rename(path, away));
  const auto turned_box = box_rect(canvas);
  reset_selected(window);
  CHECK(rects_close(box_rect(canvas), turned_box, 0.0) && reset_action(window)->isEnabled());
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("reset_transform_link.png")));
  CHECK(QFile::rename(away, path));
  reset_selected(window);
  CHECK(box_upright(canvas, 100.0, 100.0) && rects_close(box_rect(canvas), ink_rect(expected), 1e-6));
  CHECK(QFile::rename(path, away));
  press(window, Qt::Key_Return);
  CHECK(Access::active_session_undo_depth(window) == depth);
  CHECK(quads_close(placed_quad(linked()), placement.transform, 1e-9));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("reset_transform_link.png")));
  CHECK(QFile::rename(away, path));
  open_box(window);
  reset_selected(window);
  const auto preview = grab_document(window);
  press(window, Qt::Key_Return);
  CHECK(Access::active_session_undo_depth(window) == depth + 1);
  CHECK(same_layer(linked(), expected));
  CHECK(differing_pixels(preview, grab_document(window)) == 0);
  CHECK(QFile::remove(path));
}

// The slanted Dungeon Scroll title this command was asked for: upright, its raised letters whole.
void ui_reset_transform_title_screen_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Title Screen_demo.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  patchy::ui::MainWindow window;
  show_window_empty(window);
  window.resize(1500, 1000);
  window.add_document_session(patchy::psd::DocumentIo::read_file(path), QStringLiteral("Title Screen_demo.psd"));
  QApplication::processEvents();
  std::vector<patchy::LayerId> slanted;
  const auto collect = [&](auto&& self, const std::vector<patchy::Layer>& layers) -> void {
    for (const auto& layer : layers) {
      if (const auto transform = patchy::layer_is_text(layer) ? text_transform(layer) : std::nullopt;
          transform.has_value() && std::abs((*transform)[2]) > 0.01) {
        slanted.push_back(layer.id());
      }
      self(self, layer.children());
    }
  };
  collect(collect, std::as_const(Access::document(window)).layers());
  CHECK(!slanted.empty());
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  Access::select_layers(window, slanted, slanted.back());
  QApplication::processEvents();
  save_image_artifact("ui_reset_transform_title_before", window.grab().toImage());
  // The command as the Edit menu shows it, drawn over the same window.
  auto* menu = window.findChild<QMenu*>(QStringLiteral("editTransformMenu"));
  CHECK(menu != nullptr);
  if (menu != nullptr) {
    auto with_menu = window.grab();
    const QPoint corner(760, 170);
    menu->popup(window.mapToGlobal(corner));
    menu->setActiveAction(reset_action(window));
    QApplication::processEvents();
    CHECK(reset_action(window)->isEnabled());
    QPainter(&with_menu).drawPixmap(corner, menu->grab());
    menu->close();
    save_image_artifact("ui_reset_transform_menu", with_menu.toImage());
  }
  std::vector<QRectF> before;
  for (const auto id : slanted) {
    before.push_back(ink_rect(*std::as_const(Access::document(window)).find_layer(id)));
  }
  reset_selected(window);
  for (std::size_t index = 0; index < slanted.size(); ++index) {
    const auto& layer = *std::as_const(Access::document(window)).find_layer(slanted[index]);
    const auto after = ink_rect(layer);
    print_rects(layer.name().c_str(), after, before[index]);
    CHECK(upright(layer, 1.0, 1.0));
    CHECK(std::abs(after.center().x() - before[index].center().x()) <= 4.0);
    CHECK(std::abs(after.center().y() - before[index].center().y()) <= 4.0);
    CHECK(std::abs(after.height() - before[index].height()) <= 6.0);  // nothing cut off
  }
  save_image_artifact("ui_reset_transform_title_after", window.grab().toImage());
  static_cast<void>(save_and_reopen(window, "reset_transform_title.psd"));

  // In an open Free Transform of one of its lines, from the right-click menu.
  undo(window);
  require_action(window, "toolMoveAction")->trigger();
  Access::select_layers(window, {slanted.back()}, slanted.back());
  QApplication::processEvents();
  auto& box_canvas = open_box(window);
  // Right-clicked on the pasteboard, so the menu does not cover the title.
  const auto press_at = box_canvas.widget_position_for_document_point(QPoint(660, 30));
  send_mouse(box_canvas, QEvent::MouseButtonPress, press_at, Qt::RightButton, Qt::RightButton);
  send_mouse(box_canvas, QEvent::MouseButtonRelease, press_at, Qt::RightButton, Qt::NoButton);
  QApplication::processEvents();
  auto* session_menu = box_canvas.findChild<QMenu*>(QStringLiteral("canvasContextMenu"));
  CHECK(session_menu != nullptr && session_menu->isVisible());
  if (session_menu != nullptr) {
    CHECK(session_menu->actions().contains(reset_action(window)) && reset_action(window)->isEnabled());
    session_menu->setActiveAction(reset_action(window));
    QApplication::processEvents();
    auto with_menu = window.grab();
    // Where a screen wide enough for the window opens it; the offscreen one is narrower.
    QPainter(&with_menu).drawPixmap(window.mapFromGlobal(box_canvas.mapToGlobal(press_at)), session_menu->grab());
    save_image_artifact("ui_reset_transform_session_menu", with_menu.toImage());
    session_menu->close();
  }
  reset_selected(window);
  CHECK(box_upright(box_canvas, 100.0, 100.0));
  save_image_artifact("ui_reset_transform_session_upright", window.grab().toImage());
  press(window, Qt::Key_Return);
  CHECK(upright(*std::as_const(Access::document(window)).find_layer(slanted.back()), 1.0, 1.0));
  static_cast<void>(save_and_reopen(window, "reset_transform_title_session.psd"));
}

// Picked in the box, then applied: exactly the layer the command makes outside of it, in one
// history entry, with a preview that already shows it. It is one step inside the session, and Esc
// leaves the layer alone.
void ui_reset_transform_in_session_matches_the_command() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  open_fixture(window);
  auto& document = Access::document(window);
  for (const auto* name : {"point turned", "smart turned"}) {
    auto& layer = *document.find_layer(require_layer(window, name).id());
    patchy::LayerMask mask;
    mask.bounds = patchy::Rect{layer.bounds().x + 20, layer.bounds().y + 20, 90, 60};
    mask.pixels = patchy::PixelBuffer(90, 60, patchy::PixelFormat::gray8());
    mask.pixels.clear(255);
    mask.default_color = 0;
    layer.set_mask(std::move(mask));
    patchy::set_layer_mask_linked(layer, true);
  }
  Access::refresh_layer_ui(window);
  auto* step_back = require_hotkey_action(window, QStringLiteral("edit.undo"));
  auto* step_forward = require_hotkey_action(window, QStringLiteral("edit.redo"));
  for (const auto* name : {"point turned", "point slanted", "point both", "point scaled", "point mirrored",
                           "box turned", "vertical turned", "warped turned", "smart turned", "smart filtered"}) {
    std::printf("  %s\n", name);
    select(window, {name});
    const auto before = require_layer(window, name);
    reset_selected(window);
    const auto expected = require_layer(window, name);
    undo(window);

    const auto depth = Access::active_session_undo_depth(window);
    auto& canvas = open_box(window);
    const auto turned_box = box_rect(canvas);
    reset_selected(window);
    CHECK(canvas.free_transform_active());
    CHECK(box_upright(canvas, 100.0, 100.0));
    CHECK(canvas.transform_session_undo_step_count() == 1);
    CHECK(canvas.transform_session_has_changes());
    CHECK(!reset_action(window)->isEnabled());
    CHECK(same_layer(require_layer(window, name), before));
    CHECK(Access::active_session_undo_depth(window) == depth);
    // The box is the one Ctrl+T would open on the finished layer.
    const auto framed = patchy::layer_is_text(expected)
                            ? QRectF(expected.bounds().x, expected.bounds().y, expected.bounds().width,
                                     expected.bounds().height)
                            : ink_rect(expected);
    CHECK(rects_close(box_rect(canvas), framed, 1e-6));

    step_back->trigger();
    QApplication::processEvents();
    CHECK(canvas.free_transform_active() && rects_close(box_rect(canvas), turned_box, 0.0));
    CHECK(!canvas.transform_session_has_changes() && reset_action(window)->isEnabled());
    step_forward->trigger();
    QApplication::processEvents();
    CHECK(box_upright(canvas, 100.0, 100.0) && rects_close(box_rect(canvas), framed, 1e-6));

    press(window, Qt::Key_Escape);
    CHECK(same_layer(require_layer(window, name), before));
    CHECK(Access::active_session_undo_depth(window) == depth);

    open_box(window);
    reset_selected(window);
    const auto preview = grab_document(window);
    press(window, Qt::Key_Return);
    CHECK(same_layer(require_layer(window, name), expected));
    CHECK(Access::active_session_undo_depth(window) == depth + 1);
    CHECK(!reset_action(window)->isEnabled());
    const auto off = differing_pixels(preview, grab_document(window));
    if (off > 0) {
      std::printf("  [%s] preview and result differ in %d pixels\n", name, off);
      save_image_artifact("ui_reset_transform_session_preview_mismatch", preview);
    }
    CHECK(off == 0);
    undo(window);
    CHECK(same_layer(require_layer(window, name), before));
  }
}

// Moved, sized and turned further in the same transform: the turns go, the place and the size
// stay, and the result is the one applying the box first and then the command would give.
void ui_reset_transform_in_session_keeps_move_and_size() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  open_fixture(window);
  for (const auto* name : {"point slanted", "point mirrored", "box turned", "vertical turned", "warped turned",
                           "smart turned", "smart filtered"}) {
    select(window, {name});
    const auto before = require_layer(window, name);
    const auto place_box = [&](patchy::ui::CanvasWidget& canvas) {
      set_box(canvas, QPointF(24.0, -12.0), 130.0, 130.0, 35.0);
    };
    place_box(open_box(window));
    press(window, Qt::Key_Return);
    reset_selected(window);
    const auto reference = require_layer(window, name);
    undo(window);
    undo(window);
    CHECK(same_layer(require_layer(window, name), before));

    // Type keeps the middle of its upright letters in place, which is not quite the middle of
    // the turned box: the command alone moves the box's center by this much.
    auto& canvas = open_box(window);
    const auto turned_center = box_rect(canvas).center();
    reset_selected(window);
    const auto own_shift = box_rect(canvas).center() - turned_center;
    press(window, Qt::Key_Escape);

    const auto depth = Access::active_session_undo_depth(window);
    open_box(window);
    place_box(canvas);
    const auto center = box_rect(canvas).center() + own_shift;
    reset_selected(window);
    const auto box = box_rect(canvas);
    const auto pixel = 1.3 / std::min(box.width(), box.height());  // the box lands on whole pixels
    CHECK(box_upright(canvas, 130.0, 130.0, 100.0 * pixel));
    CHECK(std::abs(box.center().x() - center.x()) <= 1.0 && std::abs(box.center().y() - center.y()) <= 1.0);
    CHECK(canvas.transform_session_undo_step_count() == 2);
    const auto preview = grab_document(window);
    press(window, Qt::Key_Return);
    const auto& after = require_layer(window, name);
    CHECK(Access::active_session_undo_depth(window) == depth + 1);
    CHECK(!reset_action(window)->isEnabled());
    print_rects(name, ink_rect(after), ink_rect(reference));
    std::printf("  [%s] own shift %.2f,%.2f\n", name, own_shift.x(), own_shift.y());
    // The letters fill the box they were shown in (box and vertical type keep empty margins, and
    // the filter spreads past its layer).
    if (const std::string_view shown(name);
        shown == "point slanted" || shown == "point mirrored" || shown == "warped turned" || shown == "smart turned") {
      CHECK(rects_close(ink_rect(after), box, 2.0));
    }
    // Applying the box first turns and sizes that shift too (1.3 at 35 degrees, less the shift)
    // and rounds the letters once more.
    CHECK(rects_close(ink_rect(after), ink_rect(reference),
                      4.5 + 0.75 * std::hypot(own_shift.x(), own_shift.y())));
    if (patchy::layer_is_text(after)) {
      const double flip = std::string(name) == "point mirrored" ? -1.0 : 1.0;
      const auto transform = text_transform(after);
      CHECK(transform.has_value() && (*transform)[1] == 0.0 && (*transform)[2] == 0.0);
      CHECK(transform.has_value() && std::abs((*transform)[0] - 1.3 * flip) <= pixel &&
            std::abs((*transform)[3] - 1.3) <= pixel);
      CHECK(after.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
    } else {
      CHECK(quads_close(placed_quad(after), placed_quad(reference), 1.51));
    }
    // The preview scales the upright drawing; the letters land where it showed them.
    std::printf("  [%s] preview and result differ in %d pixels\n", name,
                differing_pixels(preview, grab_document(window), 128));
    const auto applied = after;
    undo(window);
    CHECK(same_layer(require_layer(window, name), before));
    require_hotkey_action(window, QStringLiteral("edit.redo"))->trigger();
    QApplication::processEvents();
    CHECK(same_layer(require_layer(window, name), applied));
  }
  const auto reread = save_and_reopen(window, "reset_transform_session.psd");  // for Photoshop
  for (const auto* name : {"point slanted", "box turned", "vertical turned", "warped turned"}) {
    const auto* layer = layer_named(reread, name);
    const auto transform = layer != nullptr ? text_transform(*layer) : std::nullopt;
    CHECK(transform.has_value() && std::abs((*transform)[1]) < 1e-9 && std::abs((*transform)[2]) < 1e-9);
  }
}

// What Reset leaves in the box can go on: a further turn, a flip, a second reset, Warp.
void ui_reset_transform_in_session_then_more() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  open_fixture(window);
  select(window, {"point both"});
  reset_selected(window);
  const auto expected = require_layer(window, "point both");
  undo(window);

  auto& canvas = open_box(window);
  reset_selected(window);
  CHECK(canvas.rotate_free_transform_session(90.0));
  CHECK(reset_action(window)->isEnabled());
  press(window, Qt::Key_Return);
  auto transform = text_transform(require_layer(window, "point both"));
  CHECK(transform.has_value() && std::abs((*transform)[0]) < 1e-9 && std::abs((*transform)[1] - 1.0) < 1e-4 &&
        std::abs((*transform)[2] + 1.0) < 1e-4 && std::abs((*transform)[3]) < 1e-9);
  const auto quarter = ink_rect(require_layer(window, "point both"));
  CHECK(std::abs(quarter.width() - ink_rect(expected).height()) <= 2.0 &&
        std::abs(quarter.height() - ink_rect(expected).width()) <= 2.0);
  undo(window);

  open_box(window);
  reset_selected(window);
  CHECK(canvas.flip_free_transform_session(true));
  CHECK(!reset_action(window)->isEnabled());  // mirrored, not turned
  press(window, Qt::Key_Return);
  CHECK(upright(require_layer(window, "point both"), -1.0, 1.0));
  undo(window);

  open_box(window);
  reset_selected(window);
  set_box(canvas, {}, 100.0, 100.0, 30.0);
  reset_selected(window);
  CHECK(box_upright(canvas, 100.0, 100.0));
  CHECK(canvas.transform_session_undo_step_count() == 3);
  press(window, Qt::Key_Return);
  CHECK(same_layer(require_layer(window, "point both"), expected));
  undo(window);

  // Warp takes the upright Smart Object along; its own right-click menu has no reset.
  select(window, {"smart turned"});
  const auto level = placed_quad(require_layer(window, "smart turned (upright)"));
  open_box(window);
  reset_selected(window);
  CHECK(canvas.begin_warp_transform());
  QApplication::processEvents();
  CHECK(canvas.warp_transform_active() && !reset_action(window)->isEnabled());
  CHECK(!Access::transform_session_context_actions(window).contains(reset_action(window)));
  canvas.finish_warp_transform();
  QApplication::processEvents();
  CHECK(quads_close(placed_quad(require_layer(window, "smart turned")), level, 1.01));
  CHECK(!reset_action(window)->isEnabled());
  undo(window);

  // In perspective the turn cannot be told from the distortion: said, and the box stays.
  open_box(window);
  CHECK(canvas.set_free_transform_quad({QPointF(300, 300), QPointF(430, 280), QPointF(440, 400), QPointF(310, 370)}));
  const auto distorted = canvas.free_transform_quad();
  reset_selected(window);
  CHECK(canvas.free_transform_quad() == distorted);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("distorted")));
  press(window, Qt::Key_Escape);
}

// Pixels, shapes, a selection and several layers have the session's own turn alone to take out.
void ui_reset_transform_in_session_takes_out_its_own_turn() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  patchy::ui::MainWindow window;
  open_blank(window);
  auto& document = Access::document(window);
  patchy::Layer tile(document.allocate_layer_id(), "Tile",
                     solid_pixels(120, 60, patchy::PixelFormat::rgba8(), QColor(200, 40, 40)));
  tile.set_bounds({100, 100, 120, 60});
  document.add_layer(std::move(tile));
  Access::refresh_layer_ui(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    doc.addShape("Shape", {type: "rectangle", x: 300, y: 200, width: 120, height: 60});
    var text = doc.addTextLayer("Slanted", {size: 40, x: 60, y: 300});
    text.name = "Text";
    text.transform({matrix: [1, 0, 0.25, 1, 0, 0]});
  )JS")));
  QApplication::processEvents();
  auto* action = reset_action(window);
  const auto contained = [&] { return Access::transform_session_context_actions(window).contains(action); };

  for (const auto* name : {"Tile", "Shape"}) {
    select(window, {name});
    const auto before = require_layer(window, name);
    const auto depth = Access::active_session_undo_depth(window);
    auto& canvas = open_box(window);
    const auto untouched = box_rect(canvas);
    CHECK(contained() && !action->isEnabled());
    CHECK(canvas.rotate_free_transform_session(30.0));
    CHECK(action->isEnabled());
    reset_selected(window);
    CHECK(box_upright(canvas, 100.0, 100.0) && rects_close(box_rect(canvas), untouched, 0.0));
    CHECK(!canvas.transform_session_has_changes() && !action->isEnabled());
    CHECK(canvas.transform_session_undo_step_count() == 2);
    press(window, Qt::Key_Return);  // nothing left to apply
    CHECK(same_layer(require_layer(window, name), before));
    CHECK(Access::active_session_undo_depth(window) == depth);
  }

  select(window, {"Tile"});
  auto& canvas = open_box(window);
  // A slide along the top edge: W and H stay, and so does the box's center.
  CHECK(canvas.set_free_transform_quad({QPointF(130, 100), QPointF(250, 100), QPointF(220, 160), QPointF(100, 160)}));
  reset_selected(window);
  CHECK(box_upright(canvas, 100.0, 100.0) && rects_close(box_rect(canvas), QRectF(115, 100, 120, 60), 1e-6));
  // Size, place and a flip are no turn.
  set_box(canvas, QPointF(10, 20), -150.0, 50.0, -40.0);
  reset_selected(window);
  CHECK(box_upright(canvas, -150.0, 50.0) && rects_close(box_rect(canvas), QRectF(95, 135, 180, 30), 1e-6));
  // Upside down is a turn of 180 degrees.
  CHECK(canvas.rotate_free_transform_session(180.0) && action->isEnabled());
  reset_selected(window);
  CHECK(box_upright(canvas, -150.0, 50.0));
  // Out of parallel there is no rotation and skew to take out.
  CHECK(canvas.set_free_transform_quad({QPointF(95, 135), QPointF(275, 125), QPointF(270, 170), QPointF(100, 160)}));
  CHECK(contained() && !action->isEnabled());
  press(window, Qt::Key_Escape);
  CHECK(require_layer(window, "Tile").bounds() == (patchy::Rect{100, 100, 120, 60}));

  // Several layers share one box: the text keeps the slant it had.
  select(window, {"Tile", "Text"});
  const auto slanted = require_layer(window, "Text");
  open_box(window);
  CHECK(!action->isEnabled());
  CHECK(canvas.rotate_free_transform_session(15.0) && action->isEnabled());
  reset_selected(window);
  CHECK(box_upright(canvas, 100.0, 100.0) && !action->isEnabled());
  set_box(canvas, QPointF(16, 0), 100.0, 100.0, 0.0);
  press(window, Qt::Key_Return);
  CHECK((*text_transform(require_layer(window, "Text")))[2] == (*text_transform(slanted))[2]);
  CHECK(require_layer(window, "Tile").bounds() == (patchy::Rect{116, 100, 120, 60}));
  undo(window);

  // Transform Selection turns the outline alone.
  select(window, {"Text"});
  patchy::ui::CanvasWidget::SelectionSnapshot marquee;
  marquee.selection = QRegion(QRect(60, 60, 200, 80));
  marquee.display_region = marquee.selection;
  canvas.apply_selection_snapshot(marquee);
  QApplication::processEvents();
  CHECK(canvas.begin_transform_selection());
  CHECK(contained() && !action->isEnabled());
  CHECK(canvas.rotate_free_transform_session(-20.0) && action->isEnabled());
  reset_selected(window);
  CHECK(box_upright(canvas, 100.0, 100.0));
  press(window, Qt::Key_Return);
  CHECK(canvas.selected_document_rect() == std::optional<QRect>(QRect(60, 60, 200, 80)));
  CHECK(same_layer(require_layer(window, "Text"), slanted));
}

// A heavy drag after the reset draws its stand-in from the upright layer, effects and mask too.
void ui_reset_transform_in_session_drag_stand_in() {
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  skip_without_arial_for_psd_text_preview();
  EnvironmentVariableRestorer saved_latch("PATCHY_MOVE_LIVE_LATCH_MS");
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("0"));
  patchy::ui::MainWindow window;
  open_fixture(window);
  auto& document = Access::document(window);
  auto& layer = *document.find_layer(require_layer(window, "point turned").id());
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.color = patchy::RgbColor{230, 35, 45};
  stroke.size = 5.0F;
  stroke.position = patchy::LayerStrokePosition::Outside;
  layer.layer_style().strokes.push_back(stroke);
  auto& canvas = *require_canvas(window);
  canvas.set_show_transform_drag_values(false);  // the readout is not part of the picture
  canvas.document_changed();
  Access::refresh_layer_ui(window);
  select(window, {"point turned"});
  open_box(window);
  reset_selected(window);
  const auto before = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(box_rect(canvas).center().toPoint());
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  for (const int step : {10, 20, 30, 40}) {
    send_mouse(canvas, QEvent::MouseMove, start + QPoint(step, step), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
  }
  CHECK(canvas.render_cache_diagnostics().transform_styled_proxies == before.transform_styled_proxies + 1);
  const auto dragged = grab_document(window);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(40, 40), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto off = differing_pixels(dragged, grab_document(window), 90);
  std::printf("  drag stand-in and release differ in %d pixels\n", off);
  if (off > 60) {
    save_image_artifact("ui_reset_transform_session_drag", dragged);
    save_image_artifact("ui_reset_transform_session_release", grab_document(window));
  }
  CHECK(off <= 60);
  press(window, Qt::Key_Return);
  CHECK(upright(require_layer(window, "point turned"), 1.0, 1.0));
}

}  // namespace

std::vector<patchy::test::TestCase> reset_transform_tests() {
  return {
      {"ui_reset_transform_stands_photoshop_type_upright", ui_reset_transform_stands_photoshop_type_upright},
      {"ui_reset_transform_stands_photoshop_smart_objects_upright",
       ui_reset_transform_stands_photoshop_smart_objects_upright},
      {"ui_reset_transform_restores_patchy_type", ui_reset_transform_restores_patchy_type},
      {"ui_reset_transform_after_saving_turned_type", ui_reset_transform_after_saving_turned_type},
      {"ui_reset_transform_command_state_and_place", ui_reset_transform_command_state_and_place},
      {"ui_reset_transform_takes_every_selected_layer", ui_reset_transform_takes_every_selected_layer},
      {"ui_reset_transform_keeps_missing_font_pixels", ui_reset_transform_keeps_missing_font_pixels},
      {"ui_reset_transform_linked_smart_object", ui_reset_transform_linked_smart_object},
      {"ui_reset_transform_title_screen_if_available", ui_reset_transform_title_screen_if_available},
      {"ui_reset_transform_in_session_matches_the_command", ui_reset_transform_in_session_matches_the_command},
      {"ui_reset_transform_in_session_keeps_move_and_size", ui_reset_transform_in_session_keeps_move_and_size},
      {"ui_reset_transform_in_session_then_more", ui_reset_transform_in_session_then_more},
      {"ui_reset_transform_in_session_takes_out_its_own_turn", ui_reset_transform_in_session_takes_out_its_own_turn},
      {"ui_reset_transform_in_session_drag_stand_in", ui_reset_transform_in_session_drag_stand_in},
  };
}
