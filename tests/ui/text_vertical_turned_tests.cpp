// Vertical point text that is turned, slanted, flipped or scaled keeps that in a saved PSD, at Photoshop's
// own anchor, and stays where it is through a reopen, an edit, a reset and another save
// (docs/text-render-calibration-vertical-rtl.md, "Turned vertical text").
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QTextEdit>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using Access = patchy::ui::MainWindowTestAccess;

constexpr double kPi = 3.14159265358979323846;

// Every case of a test reports before it fails.
struct Report {
  int wrong{0};
  void expect(bool good) { wrong += good ? 0 : 1; }
  void finish() const { CHECK(wrong == 0); }
};

struct Turn {
  const char* name;
  double degrees;
  double slant;  // tangent
  double scale_x;
  double scale_y;

  // Scale, then slant, then turn.
  [[nodiscard]] QTransform about(QPointF center) const {
    const double c = std::cos(degrees * kPi / 180.0);
    const double s = std::sin(degrees * kPi / 180.0);
    const QTransform linear(c * scale_x, s * scale_x, (slant * c - s) * scale_y, (slant * s + c) * scale_y, 0.0, 0.0);
    const auto moved = linear.map(center);
    return linear * QTransform::fromTranslate(center.x() - moved.x(), center.y() - moved.y());
  }
};

const std::vector<Turn> kTurns{{"turned", 30.0, 0.0, 1.0, 1.0},          {"slanted", 0.0, 0.3, 1.0, 1.0},
                               {"mirrored", 0.0, 0.0, -1.0, 1.0},        {"scaled", 0.0, 0.0, 1.5, 1.5},
                               {"stretched", 0.0, 0.0, 1.0, 1.4},        {"turned and scaled", -40.0, 0.0, 1.4, 1.4},
                               {"slanted and turned", 60.0, 0.25, 1, 1}, {"mirrored and turned", 25.0, 0.0, -1.0, 1.0}};

void open_document(patchy::ui::MainWindow& window, patchy::Document document) {
  show_window_empty(window);
  window.add_document_session(std::move(document), QStringLiteral("Turned vertical text"));
  QApplication::processEvents();
}

void open_blank(patchy::ui::MainWindow& window) {
  patchy::Document document(700, 560, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paper", solid_pixels(700, 560, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  open_document(window, std::move(document));
}

const patchy::Document& document_of(patchy::ui::MainWindow& window) {
  return std::as_const(Access::document(window));
}

const patchy::Layer& type_layer(patchy::ui::MainWindow& window, const char* name = "Type") {
  const auto* layer = layer_named(document_of(window), name);
  CHECK(layer != nullptr);
  return *layer;
}

void add_text(patchy::ui::MainWindow& window, const char* text, const char* align) {
  CHECK(run_script(window, QStringLiteral("var text = app.activeDocument.addTextLayer('%1', {font: '%2', size: 36, x: 350, "
                                          "y: 280, orientation: 'vertical', align: '%3'}); text.name = 'Type';")
                               .arg(QLatin1String(text), visual_test_font().family(), QLatin1String(align))));
  QApplication::processEvents();
}

void turn_active_layer(patchy::ui::MainWindow& window, const QTransform& map) {
  CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.transform({matrix: [%1, %2, %3, %4, %5, %6]});")
                               .arg(map.m11(), 0, 'g', 17)
                               .arg(map.m12(), 0, 'g', 17)
                               .arg(map.m21(), 0, 'g', 17)
                               .arg(map.m22(), 0, 'g', 17)
                               .arg(map.dx(), 0, 'g', 17)
                               .arg(map.dy(), 0, 'g', 17)));
  QApplication::processEvents();
}

QTransform turn_about_its_center(patchy::ui::MainWindow& window, const Turn& turn) {
  const auto bounds = type_layer(window).bounds();
  const auto map = turn.about(QPointF(bounds.x + bounds.width / 2.0, bounds.y + bounds.height / 2.0));
  turn_active_layer(window, map);
  return map;
}

std::vector<std::uint8_t> saved(patchy::ui::MainWindow& window) {
  return patchy::psd::DocumentIo::write_layered_rgb8(document_of(window));
}

QTransform transform_of(const patchy::Layer& layer, const char* key) {
  const auto stored = layer.metadata().find(key);
  const auto parsed =
      stored == layer.metadata().end() ? std::nullopt : patchy::parse_layer_affine_transform(stored->second);
  CHECK(parsed.has_value());
  const auto t = parsed.value_or(patchy::LayerAffineTransform{});
  return QTransform(t[0], t[1], t[2], t[3], t[4], t[5]);
}

// What a file says about its type layer: Photoshop's transform and the box of the letters around it.
struct Filed {
  QTransform transform;
  QRectF bounds;
  QRectF ink;
};

QRectF rect_of(const patchy::Layer& layer, const char* key) {
  const auto fields = QString::fromStdString(layer.metadata().at(key)).split(QLatin1Char(' '), Qt::SkipEmptyParts);
  CHECK(fields.size() == 4);
  return QRectF(QPointF(fields.value(0).toDouble(), fields.value(1).toDouble()),
                QPointF(fields.value(2).toDouble(), fields.value(3).toDouble()));
}

Filed filed(const std::vector<std::uint8_t>& bytes, const char* name = "Type") {
  const auto document = patchy::psd::DocumentIo::read(bytes);
  const auto* layer = layer_named(document, name);
  CHECK(layer != nullptr);
  CHECK(layer->metadata().at(patchy::kLayerMetadataTextOrientation) == patchy::kTextOrientationVertical);
  return {transform_of(*layer, patchy::kLayerMetadataPsdTextTransform),
          rect_of(*layer, patchy::kLayerMetadataPsdTextBounds), rect_of(*layer, patchy::kLayerMetadataPsdTextBoundingBox)};
}

std::string text_of(const QTransform& t) {
  char text[160];
  std::snprintf(text, sizeof(text), "[%.5f %.5f %.5f %.5f %.3f %.3f]", t.m11(), t.m12(), t.m21(), t.m22(), t.dx(), t.dy());
  return text;
}

std::string text_of(const QRectF& r) {
  char text[120];
  std::snprintf(text, sizeof(text), "%.2f,%.2f %.2fx%.2f", r.left(), r.top(), r.width(), r.height());
  return text;
}

bool linear_close(const QTransform& a, const QTransform& b, double tolerance) {
  return std::abs(a.m11() - b.m11()) <= tolerance && std::abs(a.m12() - b.m12()) <= tolerance &&
         std::abs(a.m21() - b.m21()) <= tolerance && std::abs(a.m22() - b.m22()) <= tolerance;
}

void check_transform(Report& report, const QTransform& actual, const QTransform& wanted, double linear, double place,
                     const std::string& what) {
  const bool good = linear_close(actual, wanted, linear) && std::abs(actual.dx() - wanted.dx()) <= place &&
                    std::abs(actual.dy() - wanted.dy()) <= place;
  if (!good) {
    std::printf("  %s: %s, expected %s\n", what.c_str(), text_of(actual).c_str(), text_of(wanted).c_str());
  }
  report.expect(good);
}

void check_rect(Report& report, const QRectF& actual, const QRectF& wanted, double tolerance, const std::string& what) {
  const bool good = std::abs(actual.left() - wanted.left()) <= tolerance && std::abs(actual.top() - wanted.top()) <= tolerance &&
                    std::abs(actual.right() - wanted.right()) <= tolerance &&
                    std::abs(actual.bottom() - wanted.bottom()) <= tolerance;
  if (!good) {
    std::printf("  %s: %s, expected %s\n", what.c_str(), text_of(actual).c_str(), text_of(wanted).c_str());
  }
  report.expect(good);
}

QRectF ink_of(const patchy::Layer& layer) {
  const auto ink = patchy::visible_alpha_local_bounds(layer.pixels());
  CHECK(ink.has_value());
  return ink.has_value() ? QRectF(layer.bounds().x + ink->x, layer.bounds().y + ink->y, ink->width, ink->height) : QRectF();
}

// How many solid pixels of `before` are not in `after`, or right beside it, where the whole pixel a drawing
// starts on can put them: letters that moved or went missing.
int letters_lost(const patchy::Layer& before, const patchy::Layer& after) {
  const auto alpha = [](const patchy::Layer& layer, int x, int y) {
    const auto& pixels = layer.pixels();
    x -= layer.bounds().x;
    y -= layer.bounds().y;
    return x < 0 || y < 0 || x >= pixels.width() || y >= pixels.height() ? 0 : static_cast<int>(pixels.pixel(x, y)[3]);
  };
  int lost = 0;
  for (int y = before.bounds().y; y < before.bounds().y + before.pixels().height(); ++y) {
    for (int x = before.bounds().x; x < before.bounds().x + before.pixels().width(); ++x) {
      if (alpha(before, x, y) <= 200) {
        continue;
      }
      bool found = false;
      for (int beside = 0; beside < 9 && !found; ++beside) {
        found = alpha(after, x + beside % 3 - 1, y + beside / 3 - 1) > 200;
      }
      lost += found ? 0 : 1;
    }
  }
  return lost;
}

void check_letters_stay(Report& report, const patchy::Layer& before, const patchy::Layer& after, const std::string& what) {
  const auto lost = letters_lost(before, after);
  if (lost > 0) {
    std::printf("  %s: %d solid pixels of the letters are gone, ink %s, was %s\n", what.c_str(), lost,
                text_of(ink_of(after)).c_str(), text_of(ink_of(before)).c_str());
  }
  report.expect(lost == 0);
}

void reset_type(patchy::ui::MainWindow& window, const char* name = "Type") {
  const auto id = type_layer(window, name).id();
  Access::select_layers(window, {id}, id);
  QApplication::processEvents();
  auto* action = require_action(window, "editResetRotationSkewAction");
  CHECK(action->isEnabled());
  action->trigger();
  QApplication::processEvents();
}

void set_text(patchy::ui::MainWindow& window, const char* text, const char* name = "Type") {
  const auto id = type_layer(window, name).id();
  Access::select_layers(window, {id}, id);
  CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.text = '%1';").arg(QLatin1String(text))));
  QApplication::processEvents();
}

void draw_again(patchy::ui::MainWindow& window, const char* name = "Type") {
  const auto id = type_layer(window, name).id();
  Access::select_layers(window, {id}, id);
  CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
  QApplication::processEvents();
}

// The upright file's anchor through the turn is the turned file's anchor, its boxes are the same, and the
// file opened again draws, stands upright and saves the same.
void ui_vertical_text_turned_is_saved_turned() {
  Report report;
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  for (const auto* align : {"left", "center", "right"}) {
    for (const auto* text : {"ABCD", "ABCD\\nEFG"}) {
      patchy::ui::MainWindow window;
      open_blank(window);
      patchy::ui::MainWindow second;
      for (const auto& turn : kTurns) {
        if (align != std::string("left") && &turn != &kTurns[0] && &turn != &kTurns[5] && &turn != &kTurns[6]) {
          continue;
        }
        const auto what = std::string(turn.name) + ", " + align + ", " + text;
        add_text(window, text, align);
        const auto upright = filed(saved(window));
        const auto size_of = [&window] { return std::stod(type_layer(window).metadata().at(patchy::kLayerMetadataTextSize)); };
        const auto first_size = size_of();
        const auto map = turn_about_its_center(window, turn);
        const auto& turned = type_layer(window);
        const auto shown = ink_of(turned);
        const auto bytes = saved(window);
        const auto file = filed(bytes);
        // The scale along the column goes into the size of the letters, as it does for horizontal text.
        const auto size = size_of() / first_size;
        const auto wanted = QTransform::fromScale(1.0 / size, 1.0 / size) * upright.transform * map;
        const auto anchor = map.map(QPointF(upright.transform.dx(), upright.transform.dy()));
        // Scaled letters are drawn at a whole size, which moves the end of a column by a few pixels.
        const bool rounded = size > 1.01;
        const double place = rounded ? 3.5 : 1.0;
        check_transform(report, file.transform,
                        QTransform(wanted.m11(), wanted.m12(), wanted.m21(), wanted.m22(), anchor.x(), anchor.y()), 1e-6,
                        place, what + ", transform");
        // The bounds are the letters' cells, the box inside them the letters' own ink.
        check_rect(report, file.bounds, QRectF(upright.bounds.topLeft() * size, upright.bounds.size() * size),
                   rounded ? 2.5 * size : 1.5, what + ", bounds");
        check_rect(report, file.ink, QRectF(upright.ink.topLeft() * size, upright.ink.size() * size), 2.5 * size, what + ", ink box");

        open_document(second, patchy::psd::DocumentIo::read(bytes));
        // Saved again as it is, drawn from its text, and saved after that.
        const auto again = filed(saved(second));
        check_transform(report, again.transform, file.transform, 0.0, 0.0, what + ", saved again");
        report.expect(again.bounds == file.bounds && again.ink == file.ink);
        draw_again(second);
        check_rect(report, ink_of(type_layer(second)), shown, 1.01, what + ", drawn again");
        const auto redrawn = filed(saved(second));
        check_transform(report, redrawn.transform, file.transform, 1e-6, 0.75, what + ", saved after that");
        draw_again(second);
        check_transform(report, filed(saved(second)).transform, redrawn.transform, 1e-9, 1e-6, what + ", and once more");

        if (std::abs(turn.degrees) > 0.0 || turn.slant != 0.0) {
          open_document(second, patchy::psd::DocumentIo::read(bytes));
          reset_type(second);
          reset_type(window);
          const auto stood = transform_of(type_layer(second), patchy::kLayerMetadataTextTransform);
          CHECK(std::abs(stood.m12()) < 1e-9 && std::abs(stood.m21()) < 1e-9);
          check_rect(report, ink_of(type_layer(second)), ink_of(type_layer(window)), rounded ? 3.01 : 1.01,
                     what + ", reset after reopening");
        }
        CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.remove();")));
        QApplication::processEvents();
      }
    }
  }
  report.finish();
}

// A column added on the left of turned text leaves the others where they are, in the session that turned
// it and in a file opened again, and so does typing in the Type tool.
void ui_vertical_text_turned_stays_when_edited() {
  Report report;
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  for (const auto& turn : {kTurns[0], kTurns[1], kTurns[2], kTurns[4], kTurns[5]}) {
    patchy::ui::MainWindow window;
    open_blank(window);
    add_text(window, "ABCD", "left");
    turn_about_its_center(window, turn);
    const auto bytes = saved(window);
    const auto file = filed(bytes);
    const auto original = type_layer(window);

    set_text(window, "ABCD\\nEFG");
    check_letters_stay(report, original, type_layer(window), std::string(turn.name) + ", edited");
    check_transform(report, filed(saved(window)).transform, file.transform, 1e-6, 0.75, std::string(turn.name) + ", edited and saved");

    patchy::ui::MainWindow second;
    open_document(second, patchy::psd::DocumentIo::read(bytes));
    set_text(second, "ABCD\\nEFG\\nHI");
    check_letters_stay(report, original, type_layer(second), std::string(turn.name) + ", edited after reopening");
    check_transform(report, filed(saved(second)).transform, file.transform, 1e-6, 0.75,
                    std::string(turn.name) + ", reopened, edited and saved");
    set_text(second, "ABCD");
    check_letters_stay(report, original, type_layer(second), std::string(turn.name) + ", edited back");
  }

  // A session that changes nothing leaves the text and its place as they are.
  patchy::ui::MainWindow window;
  open_blank(window);
  add_text(window, "ABCD", "left");
  turn_about_its_center(window, kTurns[0]);
  const auto before = type_layer(window);
  auto& canvas = *require_canvas(window);
  require_action_by_text(window, "Type")->trigger();
  const auto center = ink_of(before).center().toPoint();
  const auto at = canvas.widget_position_for_document_point(center);
  send_mouse(canvas, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas.findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  require_action_by_text(window, "Move")->trigger();
  QApplication::processEvents();
  CHECK(type_layer(window).metadata() == before.metadata());
  check_rect(report, ink_of(type_layer(window)), ink_of(before), 0.0, "a session without an edit");
  report.finish();
}

// How many dark pixels of `before` are light in `after` and all around there: letters the canvas shows
// somewhere else. The frame and the caret of a session only add dark pixels.
int dark_pixels_gone(const QImage& before, const QImage& after) {
  const auto dark = [](const QImage& image, int x, int y, int level) {
    return image.rect().contains(x, y) && qGray(image.pixel(x, y)) < level;
  };
  int gone = 0;
  for (int y = 0; y < before.height(); ++y) {
    for (int x = 0; x < before.width(); ++x) {
      if (!dark(before, x, y, 40)) {
        continue;
      }
      bool found = false;
      for (int beside = 0; beside < 9 && !found; ++beside) {
        found = dark(after, x + beside % 3 - 1, y + beside / 3 - 1, 110);
      }
      gone += found ? 0 : 1;
    }
  }
  return gone;
}

// Opening the Type tool on turned text shows the letters where the layer has them, and typing at their end
// leaves them there. The layer's size and its letters' sizes differ, as they do for a script's text.
void ui_vertical_text_turned_session_keeps_the_letters_in_place() {
  Report report;
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  for (const auto& turn : {kTurns[0], kTurns[1], kTurns[5]}) {
    patchy::ui::MainWindow window;
    open_blank(window);
    add_text(window, "ABCD\\nEFG", "left");
    turn_about_its_center(window, turn);
    const auto bytes = saved(window);
    for (const bool reopened : {false, true}) {
      const auto what = std::string(turn.name) + (reopened ? ", reopened" : ", drawn here");
      if (reopened) {
        open_document(window, patchy::psd::DocumentIo::read(bytes));
      }
      auto& canvas = *require_canvas(window);
      canvas.set_zoom(1.0);
      const auto shown = [&] {
        if (canvas.findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
          (void)wait_for_text_editor_settled(canvas, 3000);
        }
        CHECK(process_events_until([&] { return canvas.render_settled(); }, 20000));
        QApplication::processEvents();
        const auto page = QRect(canvas.widget_position_for_document_point(QPoint(0, 0)),
                                canvas.widget_position_for_document_point(QPoint(700, 560)));
        return canvas.grab(page.intersected(canvas.rect())).toImage();
      };
      const auto original = type_layer(window);
      Access::select_layers(window, {original.id()}, original.id());
      const auto before = shown();
      require_action_by_text(window, "Type")->trigger();
      Access::edit_text_layer(window, original.id());
      const auto opened = shown();
      auto* editor = canvas.findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
      CHECK(editor != nullptr);
      const auto check_shown = [&](const QImage& now, const char* when) {
        const auto gone = dark_pixels_gone(before, now);
        if (gone > 25) {
          std::printf("  %s, %s: %d dark pixels are gone\n", what.c_str(), when, gone);
        }
        report.expect(gone <= 25);  // under the frame's line
      };
      check_shown(opened, "session open");
      editor->moveCursor(QTextCursor::End);
      editor->insertPlainText(QStringLiteral("H"));
      check_shown(shown(), "typed");
      require_action_by_text(window, "Move")->trigger();
      QApplication::processEvents();
      check_shown(shown(), "committed");
      check_letters_stay(report, original, type_layer(window), what + ", typed and committed");
    }
  }
  report.finish();
}

// Rotate & Flip of the whole image turns the pixels without drawing the text again.
void ui_vertical_text_turned_with_its_image() {
  Report report;
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  struct Step {
    const char* name;
    std::vector<const char*> commands;
    QTransform map;  // of the 700 x 560 page
  };
  for (const auto& step : {Step{"flipped", {"image.flip_horizontal"}, QTransform(-1, 0, 0, 1, 700, 0)},
                           Step{"upside down", {"image.rotate_180"}, QTransform(-1, 0, 0, -1, 700, 560)},
                           Step{"right", {"image.rotate_cw"}, QTransform(0, 1, -1, 0, 560, 0)},
                           Step{"twice", {"image.rotate_180", "image.rotate_180"}, QTransform()}}) {
    patchy::ui::MainWindow window;
    open_blank(window);
    add_text(window, "ABCD\\nEFG", "left");
    const auto upright = filed(saved(window));
    for (const auto* command : step.commands) {
      require_hotkey_action(window, QString::fromLatin1(command))->trigger();
      QApplication::processEvents();
    }
    const auto file = filed(saved(window));
    check_transform(report, file.transform, upright.transform * step.map, 1e-9, 0.01, step.name);
    check_rect(report, file.bounds, upright.bounds, 1.0, std::string(step.name) + ", bounds");
  }
  report.finish();
}

// Photoshop's own vertical type, turned there: moved, turned further and edited in Patchy it keeps the
// file's anchor and turn.
void ui_vertical_text_turned_in_photoshop_keeps_its_turn() {
  Report report;
  patchy::test::register_test_fonts(TestFontRole::UiDefault);
  skip_without_arial_for_psd_text_preview();
  constexpr const char* kName = "vertical turned";
  const auto source = patchy::psd::DocumentIo::read_file(
      patchy::test::committed_psd_fixture_path("photoshop-reset-transform.psd"));
  const auto* original = layer_named(source, kName);
  CHECK(original != nullptr);
  const auto theirs = transform_of(*original, patchy::kLayerMetadataPsdTextTransform);
  const auto bounds = rect_of(*original, patchy::kLayerMetadataPsdTextBounds);
  CHECK(std::abs(theirs.m12()) > 0.4);
  const auto open = [&](patchy::ui::MainWindow& window) {
    open_document(window, source);
    const auto id = type_layer(window, kName).id();
    Access::select_layers(window, {id}, id);
    QApplication::processEvents();
  };
  {
    patchy::ui::MainWindow window;
    open(window);
    CHECK(run_script(window, QStringLiteral("var l = app.activeDocument.activeLayer; l.moveTo(l.x + 20, l.y - 10);")));
    const auto file = filed(saved(window), kName);
    check_transform(report, file.transform, theirs * QTransform::fromTranslate(20, -10), 1e-9, 1e-6, "moved");
    check_rect(report, file.bounds, bounds, 1e-6, "moved, bounds");
  }
  {
    patchy::ui::MainWindow window;
    open(window);
    const QTransform further(0.8, 0.6, -0.6, 0.8, 100, -60);
    turn_active_layer(window, further);
    const auto file = filed(saved(window), kName);
    check_transform(report, file.transform, theirs * further, 1e-9, 1e-6, "turned further");
    check_rect(report, file.bounds, bounds, 1e-6, "turned further, bounds");
  }
  {
    patchy::ui::MainWindow window;
    open(window);
    draw_again(window, kName);
    const auto drawn = type_layer(window, kName);
    check_rect(report, ink_of(drawn), ink_of(*original), 2.01, "drawn by Patchy");
    check_transform(report, filed(saved(window), kName).transform, theirs, 1e-6, 2.0, "drawn by Patchy, saved");
    set_text(window, "ABCD\\nEFG", kName);
    check_letters_stay(report, drawn, type_layer(window, kName), "edited");
    const auto file = filed(saved(window), kName);
    check_transform(report, file.transform, theirs, 1e-6, 2.0, "edited, saved");
    CHECK(std::abs(file.bounds.right() - bounds.right()) <= 1.5 && file.bounds.left() < bounds.left() - 20.0);
  }
  report.finish();
}

}  // namespace

std::vector<patchy::test::TestCase> text_vertical_turned_tests() {
  return {
      {"ui_vertical_text_turned_is_saved_turned", ui_vertical_text_turned_is_saved_turned},
      {"ui_vertical_text_turned_stays_when_edited", ui_vertical_text_turned_stays_when_edited},
      {"ui_vertical_text_turned_session_keeps_the_letters_in_place",
       ui_vertical_text_turned_session_keeps_the_letters_in_place},
      {"ui_vertical_text_turned_with_its_image", ui_vertical_text_turned_with_its_image},
      {"ui_vertical_text_turned_in_photoshop_keeps_its_turn", ui_vertical_text_turned_in_photoshop_keeps_its_turn},
  };
}
