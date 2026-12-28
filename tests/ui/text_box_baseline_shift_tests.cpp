// Letters moved off their line by a baseline shift draw whole in a text box, over the box's top edge
// included, and nothing about the box moves for it (docs/area-text.md, "Box text overflow"). Each
// line of a box draws inside a band of its own; the band used to ignore the shift, so raised
// letters lost everything above their line and lowered ones everything below it. Point text has no
// bands and is the reference here: the same runs, laid out the same way.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_buffer.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/main_window.hpp"
#include "ui/text_document.hpp"
#include "ui/text_layer_painter.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QTextCursor>
#include <QTextEdit>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

const QString kFamily = QStringLiteral("Carlito");
const QString kStory = QStringLiteral("Dug\nScg end");

void register_family() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/carlito/");
    for (const auto* file : {"Carlito-Regular.ttf", "Carlito-Bold.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
}

struct StyledRun {
  int start;
  int length;
  int size;
  double shift;
};

QString runs_text(const std::vector<StyledRun>& runs) {
  auto text = QStringLiteral("v8");
  for (const auto& run : runs) {
    text += QStringLiteral("\n%1\t%2\t%3\t0\t0\t#000000\t%4\tauto\t0\t1\t1\t0\t\t0\t0\t%5")
                .arg(run.start)
                .arg(run.length)
                .arg(run.size)
                .arg(kFamily)
                .arg(QString::number(run.shift, 'g', 17));
  }
  return text;
}

// "ug" stands above its line and over the box's top edge, "S" is raised into the first line, "cg"
// hangs below the second line, and "D" and "end" stay on their lines.
std::vector<StyledRun> shifted_runs() {
  return {{0, 1, 60, 0.0}, {1, 3, 44, 70.0}, {4, 1, 60, 30.0}, {5, 2, 44, -52.0}, {7, 4, 44, 0.0}};
}

std::vector<StyledRun> level_runs() {
  auto runs = shifted_runs();
  for (auto& run : runs) {
    run.shift = 0.0;
  }
  return runs;
}

patchy::ui::TextToolSettings story_settings(bool boxed, bool photoshop_layout) {
  patchy::ui::TextToolSettings settings;
  settings.text = kStory;
  settings.family = kFamily;
  settings.size = 60;
  settings.boxed = boxed;
  settings.box_width = 420;
  settings.box_height = 230;
  settings.photoshop_layout = photoshop_layout;
  return settings;
}

patchy::ui::TextRenderPlan story_plan(bool boxed, bool photoshop_layout, const std::vector<StyledRun>& runs,
                                      std::optional<QRectF> requested = std::nullopt) {
  return patchy::ui::build_text_render_plan(story_settings(boxed, photoshop_layout), Qt::black, 420, QString(),
                                            runs_text(runs), requested, 1.0, QTransform(), 1.0);
}

patchy::ui::RenderedTextPixels story_pixels(bool boxed, bool photoshop_layout, const std::vector<StyledRun>& runs,
                                            const QTransform& transform = QTransform(),
                                            std::optional<QRectF> requested = std::nullopt) {
  return patchy::ui::render_text_pixels_with_local_rect(story_settings(boxed, photoshop_layout), Qt::black, 420,
                                                        QString(), runs_text(runs), requested, 1.0, transform);
}

QImage image_of(const patchy::PixelBuffer& pixels) {
  return patchy::ui::qimage_from_pixel_buffer(pixels).convertToFormat(QImage::Format_RGBA8888);
}

QRect ink_rect(const QImage& image) {
  QRect ink;
  for (int y = 0; y < image.height(); ++y) {
    const auto* row = image.constScanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      if (row[x * 4 + 3] != 0) {
        ink = ink.isNull() ? QRect(x, y, 1, 1) : ink.united(QRect(x, y, 1, 1));
      }
    }
  }
  return ink;
}

QImage ink_only(const QImage& image) {
  return image.copy(ink_rect(image));
}

std::int64_t alpha_sum(const QImage& image) {
  std::int64_t sum = 0;
  for (int y = 0; y < image.height(); ++y) {
    const auto* row = image.constScanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      sum += row[x * 4 + 3];
    }
  }
  return sum;
}

// The first letter's top row and the whole ink's extent on the page.
struct Placed {
  QRect ink;
  int first_letter_top{0};
  bool operator==(const Placed&) const = default;
};

Placed placed(const patchy::PixelBuffer& pixels, QPoint corner) {
  const auto image = image_of(pixels);
  Placed out;
  out.ink = ink_rect(image).translated(corner);
  // Columns from the left edge of the ink to its first empty column: the "D" (nothing else starts
  // at the box's left edge except the "S", which stands below it).
  int top = image.height();
  const auto ink = ink_rect(image);
  for (int x = ink.left(); x < std::min(ink.left() + 8, image.width()); ++x) {
    for (int y = 0; y < top; ++y) {
      if (image.constScanLine(y)[x * 4 + 3] > 128) {
        top = y;
        break;
      }
    }
  }
  out.first_letter_top = top + corner.y();
  return out;
}

std::string text_of(const QRect& rect) {
  return std::to_string(rect.left()) + "," + std::to_string(rect.top()) + " " + std::to_string(rect.width()) + "x" +
         std::to_string(rect.height());
}

// Both layouts, both buffers (a layer's own render and an edit session's, which asks for a
// rect), plain and through a sheared and a scaled transform.
void ui_text_box_baseline_shift_draws_letters_whole() {
  register_family();
  const std::vector<std::pair<const char*, QTransform>> transforms = {
      {"plain", QTransform()},
      {"sheared", QTransform(1.0, 0.0, -0.25, 1.0, 40.0, 30.0)},
      {"turned", QTransform().rotate(12.0)},
      {"scaled", QTransform::fromScale(1.5, 1.5)},
  };
  for (const bool photoshop_layout : {false, true}) {
    for (const auto& [name, transform] : transforms) {
      const auto point = story_pixels(false, photoshop_layout, shifted_runs(), transform);
      const auto whole = ink_only(image_of(point.pixels));
      for (const bool session : {false, true}) {
        const auto requested = session ? std::optional<QRectF>(QRectF(0.0, 0.0, 420.0, 230.0)) : std::nullopt;
        const auto box = story_pixels(true, photoshop_layout, shifted_runs(), transform, requested);
        const auto drawn = ink_only(image_of(box.pixels));
        std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << ' ' << name
                  << (session ? " session" : " layer") << ": box ink " << drawn.width() << 'x' << drawn.height()
                  << " alpha " << alpha_sum(drawn) << ", point ink " << whole.width() << 'x' << whole.height()
                  << " alpha " << alpha_sum(whole) << '\n';
        // A turned line lands on another part of the pixel grid, so its edges may differ a little.
        CHECK(std::abs(drawn.width() - whole.width()) <= 1);
        CHECK(std::abs(drawn.height() - whole.height()) <= 1);
        CHECK(std::abs(alpha_sum(drawn) - alpha_sum(whole)) <= alpha_sum(whole) / 100);
        if (transform.isIdentity()) {
          CHECK(drawn == whole);
        }
      }
    }
  }
}

// The raster starts higher, and the letters that did not move are where they were.
void ui_text_box_baseline_shift_keeps_the_box_in_place() {
  register_family();
  for (const bool photoshop_layout : {false, true}) {
    for (const bool session : {false, true}) {
      const auto requested = session ? std::optional<QRectF>(QRectF(0.0, 0.0, 420.0, 230.0)) : std::nullopt;
      const auto level = story_pixels(true, photoshop_layout, level_runs(), QTransform(), requested);
      const auto shifted = story_pixels(true, photoshop_layout, shifted_runs(), QTransform(), requested);
      const auto before = placed(level.pixels, level.local_rect.topLeft().toPoint());
      const auto after = placed(shifted.pixels, shifted.local_rect.topLeft().toPoint());
      std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << (session ? " session" : " layer")
                << ": level ink " << text_of(before.ink) << " D at " << before.first_letter_top << ", shifted ink "
                << text_of(after.ink) << " D at " << after.first_letter_top << '\n';
      CHECK(after.first_letter_top == before.first_letter_top);
      CHECK(after.ink.left() == before.ink.left());
      CHECK(after.ink.top() < 0);                    // over the box's top edge
      CHECK(shifted.local_rect.top() <= after.ink.top());
      CHECK(shifted.local_rect.left() == level.local_rect.left());
      CHECK(shifted.local_rect.width() == level.local_rect.width());
      // The writer reads this from the raster's top row.
      CHECK(level.metrics.first_baseline.has_value() && shifted.metrics.first_baseline.has_value());
      if (level.metrics.first_baseline && shifted.metrics.first_baseline) {
        CHECK(std::abs((*shifted.metrics.first_baseline + shifted.local_rect.top()) -
                       (*level.metrics.first_baseline + level.local_rect.top())) < 1.01);
      }
      CHECK(shifted.metrics.box_baseline_inset == level.metrics.box_baseline_inset);
    }
  }
}

// A shift is a distance: 30 px more of it puts the letters 30 px higher, in a box and as point text.
// Patchy's own layout, which Qt draws, used to move them by the font's line height per em (1.22 here).
void ui_text_box_baseline_shift_moves_letters_by_its_size() {
  register_family();
  for (const bool photoshop_layout : {false, true}) {
    for (const bool boxed : {false, true}) {
      const auto top_at = [&](double shift) {
        const auto drawn =
            story_pixels(boxed, photoshop_layout, {{0, 1, 60, 0.0}, {1, 3, 60, shift}, {4, 7, 60, 0.0}});
        return placed(drawn.pixels, drawn.local_rect.topLeft().toPoint()).ink.top();
      };
      const auto moved = top_at(70.0) - top_at(100.0);
      std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << (boxed ? " box" : " point")
                << ": 30 px more shift moves the letters " << moved << " px\n";
      CHECK(std::abs(moved - 30) <= 1);
    }
  }
}

// Text without a shift keeps the band, the raster and the pixels it always had; superscript that
// fits its line does too.
void ui_text_box_without_baseline_shift_is_unchanged() {
  register_family();
  for (const bool photoshop_layout : {false, true}) {
    for (const bool session : {false, true}) {
      const QRectF frame(0.0, 0.0, 420.0, 230.0);
      const auto plan =
          story_plan(true, photoshop_layout, level_runs(), session ? std::optional<QRectF>(frame) : std::nullopt);
      CHECK(plan.line_render_items.size() == 2U);
      const QFontMetricsF metrics(plan.built.font);
      const auto bottom_bleed = std::max(2.0, std::ceil(std::max(metrics.descent(), metrics.leading())) + 2.0);
      auto bands = frame;
      for (const auto& item : plan.line_render_items) {
        const auto line = item.line.rect().translated(item.block_origin);
        CHECK(item.clip_rect == QRectF(-2.0, line.top() - 2.0, 424.0, line.height() + 2.0 + bottom_bleed));
        bands = bands.united(item.clip_rect);
      }
      if (photoshop_layout || session) {
        CHECK(plan.local_rect == bands);
      } else {
        CHECK(plan.local_rect == QRectF(0.0, 0.0, 420.0, std::max(230.0, bands.bottom())));
      }
    }
  }

  MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var d = app.newDocument(500, 300);
    var plain = d.addTextLayer('x2 and H2O', {font: 'Carlito', size: 48, x: 30, y: 30, box: {width: 400, height: 90}});
    plain.name = 'Plain';
    var scripts = d.addTextLayer('x2 and H2O', {font: 'Carlito', size: 48, x: 30, y: 150, box: {width: 400, height: 90}});
    scripts.name = 'Scripts';
    var run = {font: 'Carlito', size: 48};
    scripts.setTextRuns([
      Object.assign({text: 'x'}, run), Object.assign({text: '2', script: 'superscript'}, run),
      Object.assign({text: ' and H'}, run), Object.assign({text: '2', script: 'subscript'}, run),
      Object.assign({text: 'O'}, run)]);
  )JS")));
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  const auto* plain = layer_named(document, "Plain");
  const auto* scripts = layer_named(document, "Scripts");
  CHECK(plain != nullptr && scripts != nullptr);
  if (plain == nullptr || scripts == nullptr) {
    return;
  }
  CHECK(plain->bounds().x == 30 && plain->bounds().y == 30 && plain->bounds().width == 400);
  std::cout << "  scripts layer " << scripts->bounds().x << ',' << scripts->bounds().y << ' '
            << scripts->bounds().width << 'x' << scripts->bounds().height << '\n';
  const auto top_of = [](const patchy::Layer& layer) {
    return placed(layer.pixels(), QPoint(layer.bounds().x, layer.bounds().y)).ink;
  };
  // Both 2s fit the band their line always had, so the raster is the frame's: the superscript
  // stands a little over the H, the subscript hangs under the baseline.
  CHECK(scripts->bounds().x == 30 && scripts->bounds().y == 150);
  CHECK(scripts->bounds().width == plain->bounds().width && scripts->bounds().height == plain->bounds().height);
  CHECK(top_of(*scripts).top() - 150 < top_of(*plain).top() - 30);
  CHECK(top_of(*scripts).bottom() - 150 > top_of(*plain).bottom() - 30);
}

// A raised line below the frame stays hidden: its line does not fit, wherever its letters stand.
void ui_text_box_baseline_shift_does_not_unhide_a_line() {
  register_family();
  for (const bool photoshop_layout : {false, true}) {
    auto settings = story_settings(true, photoshop_layout);
    settings.box_height = 80;  // the first line only
    const auto plan = patchy::ui::build_text_render_plan(settings, Qt::black, 420, QString(),
                                                         runs_text({{0, 4, 60, 0.0}, {4, 7, 60, 70.0}}), std::nullopt,
                                                         1.0, QTransform(), 1.0);
    CHECK(plan.line_render_items.size() == 1U);
    CHECK(plan.hidden_lines);
    // Lowered letters do not hide the line they belong to either.
    const auto lowered = patchy::ui::build_text_render_plan(settings, Qt::black, 420, QString(),
                                                            runs_text({{0, 4, 60, -200.0}, {4, 7, 60, 0.0}}),
                                                            std::nullopt, 1.0, QTransform(), 1.0);
    CHECK(lowered.line_render_items.size() == 1U);
    CHECK(lowered.local_rect.bottom() > 200.0);
  }
}

struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};
  patchy::LayerId id{};

  explicit Scene(bool photoshop_layout, const std::vector<StyledRun>& runs) {
    register_family();
    show_window(window);
    window.resize(1100, 800);
    CHECK(run_script(window, QStringLiteral(R"JS(
      var d = app.newDocument(560, 420);
      var t = d.addTextLayer('Dug\nScg end', {font: 'Carlito', size: 60, x: 60, y: 110, color: '#000000',
                                              box: {width: 420, height: 230}});
      t.name = 'Title';
    )JS")));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    const auto* title = layer_named(std::as_const(document()), "Title");
    CHECK(title != nullptr);
    id = title->id();
    auto& metadata = document().find_layer(id)->metadata();
    if (photoshop_layout) {
      metadata[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
    }
    metadata[patchy::kLayerMetadataTextRuns] = runs_text(runs).toStdString();
    rerender();
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer() { return *std::as_const(document()).find_layer(id); }
  [[nodiscard]] Placed ink() { return placed(layer().pixels(), QPoint(layer().bounds().x, layer().bounds().y)); }

  void rerender() {
    document().set_active_layer(id);
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
    settle();
  }

  void settle() {
    QApplication::processEvents();
    CHECK(process_events_until([this] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  }

  QTextEdit* edit(QPoint document_point) {
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const auto click = canvas->widget_position_for_document_point(document_point);
    send_mouse(*canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
    process_events_for(200);
    settle();
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    return editor;
  }

  void commit() {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
    settle();
  }

  // What an open session shows for the text: the preview layer standing in for the edited one.
  [[nodiscard]] std::optional<Placed> preview(const QTextEdit& editor) {
    const auto value = editor.property("patchy.textPreviewLayerId");
    CHECK(value.isValid());
    if (!value.isValid()) {
      return std::nullopt;
    }
    const auto* shown = std::as_const(document()).find_layer(static_cast<patchy::LayerId>(value.toULongLong()));
    CHECK(shown != nullptr);
    return shown == nullptr ? std::nullopt
                            : std::optional<Placed>(placed(shown->pixels(), QPoint(shown->bounds().x, shown->bounds().y)));
  }

  // The canvas as the document says it should look, without the editor's own chrome.
  [[nodiscard]] QImage page() {
    settle();
    return canvas->grab().toImage().convertToFormat(QImage::Format_RGBA8888);
  }
};

// The layer, an open session, its commit, Undo and a saved PSD agree on the letters and on where the
// box is, and Undo leaves nothing of an edit on the canvas, over the box's top edge included.
void ui_text_box_baseline_shift_session_commit_undo_and_psd() {
  for (const bool photoshop_layout : {false, true}) {
    Scene scene(photoshop_layout, shifted_runs());
    const auto whole = ink_only(image_of(story_pixels(false, photoshop_layout, shifted_runs()).pixels));
    const auto drawn = scene.ink();
    std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << " layer ink " << text_of(drawn.ink)
              << " D at " << drawn.first_letter_top << ", whole " << whole.width() << 'x' << whole.height() << '\n';
    CHECK(drawn.ink.size() == whole.size());
    CHECK(drawn.ink.top() < 110);

    // An unchanged session shows and applies the same thing.
    auto* editor = scene.edit(QPoint(80, 150));
    if (editor == nullptr) {
      return;
    }
    const auto shown = scene.preview(*editor);
    CHECK(shown.has_value() && *shown == drawn);
    save_widget_artifact(std::string("text_box_baseline_shift_session_") + (photoshop_layout ? "photoshop" : "natural"),
                         *scene.canvas);
    scene.commit();
    CHECK(scene.ink() == drawn);
    // That commit wrote this test's runs the way Patchy does; the next one has nothing to add.
    const auto undo_depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
    editor = scene.edit(QPoint(80, 150));
    if (editor == nullptr) {
      return;
    }
    scene.commit();
    CHECK(scene.ink() == drawn);
    CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == undo_depth);

    // Typing keeps the box where it is; Undo puts every pixel of the page back.
    require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
    const auto rest = scene.page();
    editor = scene.edit(QPoint(80, 150));
    if (editor == nullptr) {
      return;
    }
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(QStringLiteral("s"));
    process_events_for(150);
    const auto typed = scene.preview(*editor);
    CHECK(typed.has_value() && typed->first_letter_top == drawn.first_letter_top && typed->ink.top() == drawn.ink.top() &&
          typed->ink.left() == drawn.ink.left() && typed->ink.bottom() == drawn.ink.bottom());
    scene.commit();
    CHECK(typed.has_value() && scene.ink() == *typed);
    MainWindowTestAccess::undo(scene.window);
    CHECK(scene.ink() == drawn);
    CHECK(scene.page() == rest);

    const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(scene.document()));
    const auto* saved = layer_named(reopened, "Title");
    CHECK(saved != nullptr);
    if (saved != nullptr) {
      CHECK(placed(saved->pixels(), QPoint(saved->bounds().x, saved->bounds().y)).ink == drawn.ink);
    }
  }
}

// The PSD opened again edits in place: the raised letters stand over the frame, and the frame, not
// they, places the text.
void ui_text_box_baseline_shift_reopened_psd_edits_in_place() {
  for (const bool photoshop_layout : {false, true}) {
    // `cut`: the layer as Patchy drew it before, the letters gone above the box's first line.
    for (const bool cut : {false, true}) {
      Scene scene(photoshop_layout, shifted_runs());
      const auto drawn = scene.ink();
      if (cut) {
        auto* layer = scene.document().find_layer(scene.id);
        auto pixels = std::as_const(*layer).pixels();
        const auto bounds = std::as_const(*layer).bounds();
        // The old band's top: 2 px over the first line's box.
        const auto level = story_plan(true, photoshop_layout, level_runs());
        const int band_top = 110 + static_cast<int>(std::floor(level.line_render_items.front().clip_rect.top()));
        for (int y = 0; y < std::min(pixels.height(), band_top - bounds.y); ++y) {
          for (int x = 0; x < pixels.width(); ++x) {
            pixels.pixel(x, y)[3] = 0;
          }
        }
        layer->set_pixels(std::move(pixels));
        layer->set_bounds(bounds);
      }
      const auto path = QDir::current().absoluteFilePath(
          QStringLiteral("test-artifacts/text-box-baseline-shift-%1%2.psd")
              .arg(photoshop_layout ? QStringLiteral("photoshop") : QStringLiteral("natural"),
                   cut ? QStringLiteral("-cut") : QString()));
      CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.saveAs('%1'); app.open('%1');").arg(path)));
      scene.canvas = require_canvas(scene.window);
      scene.canvas->set_zoom(1.0);
      const auto* title = layer_named(std::as_const(scene.document()), "Title");
      CHECK(title != nullptr);
      if (title == nullptr) {
        return;
      }
      scene.id = title->id();
      auto* editor = scene.edit(QPoint(80, 150));
      if (editor == nullptr) {
        return;
      }
      editor->moveCursor(QTextCursor::End);
      editor->insertPlainText(QStringLiteral("s"));
      process_events_for(150);
      scene.commit();
      const auto edited = scene.ink();
      std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << (cut ? " cut" : " whole") << ": first ink "
                << text_of(drawn.ink) << " D at " << drawn.first_letter_top << ", edited after reopening "
                << text_of(edited.ink) << " D at " << edited.first_letter_top << '\n';
      CHECK(edited.first_letter_top == drawn.first_letter_top);
      CHECK(edited.ink.topLeft() == drawn.ink.topLeft());
      CHECK(edited.ink.bottom() == drawn.ink.bottom());
      // And once more, from the committed layer.
      editor = scene.edit(QPoint(80, 150));
      if (editor == nullptr) {
        return;
      }
      scene.commit();
      CHECK(scene.ink() == edited);
    }
  }
}

// A sheared box draws its raised letters whole on the layer and in the
// session, which edits over the transformed overlay.
void ui_text_box_baseline_shift_sheared_layer_session() {
  for (const bool photoshop_layout : {false, true}) {
    Scene scene(photoshop_layout, shifted_runs());
    scene.document().find_layer(scene.id)->metadata()[patchy::kLayerMetadataTextTransform] = "1 0 -0.2 1 90 110";
    scene.rerender();
    const auto whole = ink_rect(image_of(
        story_pixels(false, photoshop_layout, shifted_runs(), QTransform(1.0, 0.0, -0.2, 1.0, 0.0, 0.0)).pixels));
    const auto drawn = scene.ink();
    std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << " sheared ink " << text_of(drawn.ink)
              << ", whole " << text_of(whole) << '\n';
    // The box is resampled through the shear, which softens its edges by a pixel on each side.
    CHECK(std::abs(drawn.ink.width() - whole.width()) <= 4 && std::abs(drawn.ink.height() - whole.height()) <= 4);
    auto* editor = scene.edit(QPoint(110, 150));
    if (editor == nullptr) {
      return;
    }
    const auto shown = scene.preview(*editor);
    CHECK(shown.has_value() && shown->ink == drawn.ink);
    save_widget_artifact(
        std::string("text_box_baseline_shift_sheared_session_") + (photoshop_layout ? "photoshop" : "natural"),
        *scene.canvas);
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(QStringLiteral("s"));
    process_events_for(150);
    scene.commit();
    CHECK(scene.ink().ink.top() == drawn.ink.top());
    CHECK(scene.ink().ink.left() == drawn.ink.left());
  }
}

// A text layer that arrives without a raster is drawn from its settings for Rasterize and Merge, at
// the corner of its box; a raster that starts over the box may not push the letters down.
void ui_text_box_baseline_shift_rasterizes_and_merges_in_place() {
  for (const bool photoshop_layout : {false, true}) {
    for (const bool merge : {false, true}) {
      Scene scene(photoshop_layout, shifted_runs());
      const auto drawn = scene.ink();
      const auto page = patchy::Compositor{}.flatten_rgb8(std::as_const(scene.document()));
      auto* layer = scene.document().find_layer(scene.id);
      layer->set_pixels(patchy::PixelBuffer());
      layer->set_bounds(patchy::Rect{60, 110, 420, 230});
      scene.document().set_active_layer(scene.id);
      require_action(scene.window, merge ? "layerMergeDownAction" : "layerRasterizeAction")->trigger();
      scene.settle();
      const auto after = patchy::Compositor{}.flatten_rgb8(std::as_const(scene.document()));
      const auto expected = page.data();
      const auto actual = after.data();
      const bool same = std::equal(expected.begin(), expected.end(), actual.begin(), actual.end());
      if (!same) {
        std::cout << "  " << (photoshop_layout ? "photoshop" : "natural") << (merge ? " merged" : " rasterized")
                  << " differs\n";
      }
      CHECK(same);
      if (!merge) {
        const auto* raster = layer_named(std::as_const(scene.document()), "Title");
        CHECK(raster != nullptr && !patchy::layer_is_text(*raster));
        if (raster != nullptr) {
          CHECK(placed(raster->pixels(), QPoint(raster->bounds().x, raster->bounds().y)) == drawn);
        }
      }
    }
  }
}

// The PDF and SVG export draw the same plan through a painter.
void ui_text_box_baseline_shift_vector_output_matches_the_layer() {
  Scene scene(true, shifted_runs());
  QImage page(560, 420, QImage::Format_RGBA8888);
  page.fill(Qt::transparent);
  {
    QPainter painter(&page);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    std::string note;
    CHECK(patchy::ui::draw_text_layer_to_painter(scene.layer(), painter, false, &note));
  }
  const auto drawn = scene.ink();
  std::cout << "  painter ink " << text_of(ink_rect(page)) << ", layer ink " << text_of(drawn.ink) << '\n';
  CHECK(ink_rect(page) == drawn.ink);
  CHECK(drawn.ink.size() == ink_rect(image_of(story_pixels(false, true, shifted_runs()).pixels)).size());
}

}  // namespace

std::vector<patchy::test::TestCase> text_box_baseline_shift_tests() {
  return {
      {"ui_text_box_baseline_shift_draws_letters_whole", ui_text_box_baseline_shift_draws_letters_whole},
      {"ui_text_box_baseline_shift_keeps_the_box_in_place", ui_text_box_baseline_shift_keeps_the_box_in_place},
      {"ui_text_box_baseline_shift_moves_letters_by_its_size", ui_text_box_baseline_shift_moves_letters_by_its_size},
      {"ui_text_box_without_baseline_shift_is_unchanged", ui_text_box_without_baseline_shift_is_unchanged},
      {"ui_text_box_baseline_shift_does_not_unhide_a_line", ui_text_box_baseline_shift_does_not_unhide_a_line},
      {"ui_text_box_baseline_shift_session_commit_undo_and_psd",
       ui_text_box_baseline_shift_session_commit_undo_and_psd},
      {"ui_text_box_baseline_shift_reopened_psd_edits_in_place",
       ui_text_box_baseline_shift_reopened_psd_edits_in_place},
      {"ui_text_box_baseline_shift_sheared_layer_session", ui_text_box_baseline_shift_sheared_layer_session},
      {"ui_text_box_baseline_shift_rasterizes_and_merges_in_place",
       ui_text_box_baseline_shift_rasterizes_and_merges_in_place},
      {"ui_text_box_baseline_shift_vector_output_matches_the_layer",
       ui_text_box_baseline_shift_vector_output_matches_the_layer},
  };
}
