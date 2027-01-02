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
#include "ui/text_area_layout.hpp"
#include "ui/text_document.hpp"
#include "ui/text_layer_painter.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPointer>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextLayout>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <utility>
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

// ---- Editing: the highlight, the caret and clicks follow the letters ----

struct Story {
  QString text;
  std::vector<StyledRun> runs;
};

Story shifted_story() {
  return {kStory, shifted_runs()};
}

// A game title's setting: the second line's letters stand in the first line's band, and every
// letter but the first is off its line.
Story title_story() {
  return {QStringLiteral("Dungeon\nScroll"),
          {{0, 1, 65, 0.0}, {1, 7, 50, 21.0}, {8, 1, 65, 35.0}, {9, 5, 50, 60.0}}};
}

Story level_story(Story story) {
  for (auto& run : story.runs) {
    run.shift = 0.0;
  }
  return story;
}

double shift_at(const Story& story, int position) {
  for (const auto& run : story.runs) {
    if (position >= run.start && position < run.start + run.length) {
      return run.shift;
    }
  }
  return 0.0;
}

patchy::ui::TextToolSettings settings_of(const Story& story, bool boxed, bool photoshop_layout) {
  auto settings = story_settings(boxed, photoshop_layout);
  settings.text = story.text;
  return settings;
}

patchy::ui::TextRenderPlan plan_of(const Story& story, bool boxed, bool photoshop_layout) {
  return patchy::ui::build_text_render_plan(settings_of(story, boxed, photoshop_layout), Qt::black, 420, QString(),
                                            runs_text(story.runs), std::nullopt, 1.0, QTransform(), 1.0);
}

patchy::ui::TextLineGeometry geometry_of(const patchy::ui::TextRenderPlan& plan, bool boxed, bool photoshop_layout) {
  return patchy::ui::TextLineGeometry::build(*plan.built.document, boxed, photoshop_layout);
}

// Where [start, start + length) is drawn, in text-local pixels: the story rendered with those
// characters in red, so the answer comes from the pixels and not from the layout.
QRect drawn_letters(const Story& story, bool boxed, bool photoshop_layout, int start, int length) {
  auto text = QStringLiteral("v8");
  for (const auto& run : story.runs) {
    const int end = run.start + run.length;
    int from = run.start;
    while (from < end) {
      const bool red = from >= start && from < start + length;
      const int to = std::min(end, red ? start + length : (from < start ? start : end));
      text += QStringLiteral("\n%1\t%2\t%3\t0\t0\t%4\t%5\tauto\t0\t1\t1\t0\t\t0\t0\t%6")
                  .arg(from)
                  .arg(to - from)
                  .arg(run.size)
                  .arg(red ? QStringLiteral("#ff0000") : QStringLiteral("#000000"))
                  .arg(kFamily)
                  .arg(QString::number(run.shift, 'g', 17));
      from = to;
    }
  }
  const auto rendered = patchy::ui::render_text_pixels_with_local_rect(
      settings_of(story, boxed, photoshop_layout), Qt::black, 420, QString(), text, std::nullopt, 1.0, QTransform());
  const auto image = image_of(rendered.pixels);
  QRect ink;
  for (int y = 0; y < image.height(); ++y) {
    const auto* row = image.constScanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      if (row[x * 4] > 100 && row[x * 4 + 3] > 60) {
        ink = ink.isNull() ? QRect(x, y, 1, 1) : ink.united(QRect(x, y, 1, 1));
      }
    }
  }
  return ink.isNull() ? ink : ink.translated(rendered.local_rect.topLeft().toPoint());
}

std::string text_of(const QRectF& rect) {
  return text_of(rect.toAlignedRect());
}

bool visible_character(const Story& story, int position) {
  return position >= 0 && position < story.text.size() && !story.text.at(position).isSpace();
}

struct Setting {
  bool photoshop_layout;
  bool boxed;
  [[nodiscard]] std::string name() const {
    return std::string(photoshop_layout ? "photoshop" : "natural") + (boxed ? " box" : " point");
  }
};

constexpr std::array<Setting, 4> kSettings = {{{false, true}, {true, true}, {false, false}, {true, false}}};

// Each run's highlight stands on the letters as drawn, one rect for neighbours with the same shift.
void ui_text_box_baseline_shift_highlight_follows_letters() {
  register_family();
  for (const auto& setting : kSettings) {
    for (const auto& story : {shifted_story(), title_story()}) {
      const auto plan = plan_of(story, setting.boxed, setting.photoshop_layout);
      const auto geometry = geometry_of(plan, setting.boxed, setting.photoshop_layout);
      std::size_t expected_rects = 0;
      double previous_shift = 0.0;
      bool line_start = true;
      for (int position = 0; position < story.text.size(); ++position) {
        if (story.text.at(position) == QLatin1Char('\n')) {
          line_start = true;
          continue;
        }
        const auto shift = shift_at(story, position);
        if (line_start || shift != previous_shift) {
          ++expected_rects;
        }
        line_start = false;
        previous_shift = shift;
      }
      const auto all = geometry.selection_rects(0, static_cast<int>(story.text.size()));
      CHECK(all.size() == expected_rects);
      for (const auto& run : story.runs) {
        int length = run.length;
        while (length > 0 && !visible_character(story, run.start + length - 1)) {
          --length;
        }
        const auto ink = QRectF(drawn_letters(story, setting.boxed, setting.photoshop_layout, run.start, length));
        const auto rects = geometry.selection_rects(run.start, run.start + length);
        CHECK(rects.size() == 1U && !ink.isEmpty());
        if (rects.size() != 1U || ink.isEmpty()) {
          continue;
        }
        const auto& rect = rects.front();
        std::cout << "  " << setting.name() << ' ' << story.text.mid(run.start, length).trimmed().toStdString()
                  << ": drawn " << text_of(ink) << ", highlight " << text_of(rect) << '\n';
        CHECK(rect.top() <= ink.top() + 1.0 && rect.bottom() >= ink.bottom() - 1.0);
        CHECK(rect.left() <= ink.left() + 3.0 && rect.right() >= ink.right() - 3.0);
        if (run.shift != 0.0) {
          // No taller than the letters' own font asks for.
          CHECK(rect.height() < 1.4 * run.size);
        }
        // Selecting everything highlights these letters at the same place.
        CHECK(std::any_of(all.begin(), all.end(), [&](const QRectF& whole) {
          return std::abs(whole.top() - rect.top()) < 0.01 && std::abs(whole.bottom() - rect.bottom()) < 0.01 &&
                 whole.left() <= rect.left() + 0.01 && whole.right() >= rect.right() - 0.01;
        }));
      }
    }
    // Two sizes with one shift are one rect, as tall as the larger.
    const Story sizes{kStory, {{0, 1, 60, 0.0}, {1, 1, 30, 70.0}, {2, 2, 44, 70.0}, {4, 7, 60, 0.0}}};
    const auto plan = plan_of(sizes, setting.boxed, setting.photoshop_layout);
    const auto geometry = geometry_of(plan, setting.boxed, setting.photoshop_layout);
    const auto both = geometry.selection_rects(1, 3);
    const auto large = geometry.selection_rects(2, 3);
    CHECK(both.size() == 1U && large.size() == 1U);
    if (both.size() == 1U && large.size() == 1U) {
      CHECK(both.front().top() == large.front().top() && both.front().bottom() == large.front().bottom());
      CHECK(both.front().width() > large.front().width());
    }
  }
  // Spaces off their neighbours' place are highlighted, and hit, with the letters beside them.
  for (const auto& setting : kSettings) {
    const Story spaced{QStringLiteral("Dungeon\n Scroll "),
                       {{0, 1, 65, 0.0}, {1, 7, 50, 21.0}, {8, 1, 65, 0.0}, {9, 1, 65, 35.0}, {10, 5, 50, 60.0}, {15, 1, 65, 35.0}}};
    const auto plan = plan_of(spaced, setting.boxed, setting.photoshop_layout);
    const auto geometry = geometry_of(plan, setting.boxed, setting.photoshop_layout);
    const auto line = geometry.selection_rects(8, 16);
    const auto letter = geometry.selection_rects(9, 10);
    const auto letters = geometry.selection_rects(10, 15);
    CHECK(line.size() == 2U && letter.size() == 1U && letters.size() == 1U);
    if (line.size() == 2U && letter.size() == 1U && letters.size() == 1U) {
      CHECK(line[0].top() == letter[0].top() && line[0].bottom() == letter[0].bottom());
      CHECK(line[0].left() < letter[0].left() - 5.0 && line[0].right() == letter[0].right());
      CHECK(line[1].top() == letters[0].top() && line[1].bottom() == letters[0].bottom());
      CHECK(line[1].left() == letters[0].left() && line[1].right() > letters[0].right() + 5.0);
      const auto before = geometry.position_at(QPointF(letter[0].left() - 6.0, letter[0].center().y()));
      const auto after = geometry.position_at(QPointF(letters[0].right() + 6.0, letters[0].center().y()));
      CHECK(before == 8 || before == 9);
      CHECK(after == 15 || after == 16);
    }
    // An unshifted space beside a superscript stays with the unshifted letters of its line.
    const Story scripted{QStringLiteral("Dung "), {{0, 3, 60, 0.0}, {3, 1, 30, 20.0}, {4, 1, 60, 0.0}}};
    const auto scripted_plan = plan_of(scripted, setting.boxed, setting.photoshop_layout);
    const auto split = geometry_of(scripted_plan, setting.boxed, setting.photoshop_layout).selection_rects(0, 5);
    CHECK(split.size() == 3U);
    if (split.size() == 3U) {
      CHECK(split[0].top() == split[2].top() && split[0].bottom() == split[2].bottom() && split[1].top() != split[0].top());
    }
  }
}

// The caret stands at the letter before it (what typing there continues), at the first letter at
// the start of a line, and no letter moves sideways for a shift.
void ui_text_box_baseline_shift_caret_stands_at_the_letters() {
  register_family();
  for (const auto& setting : kSettings) {
    for (const auto& story : {shifted_story(), title_story()}) {
      const auto plan = plan_of(story, setting.boxed, setting.photoshop_layout);
      const auto geometry = geometry_of(plan, setting.boxed, setting.photoshop_layout);
      const auto level = level_story(story);
      const auto level_plan = plan_of(level, setting.boxed, setting.photoshop_layout);
      const auto level_geometry = geometry_of(level_plan, setting.boxed, setting.photoshop_layout);
      for (int position = 0; position <= story.text.size(); ++position) {
        const bool line_start = position == 0 || story.text.at(position - 1) == QLatin1Char('\n');
        const int letter = line_start ? position : position - 1;
        const auto caret = geometry.caret_rect(position);
        CHECK(caret.height() > 0.0);
        CHECK(std::abs(caret.left() - level_geometry.caret_rect(position).left()) < 0.01);
        if (!visible_character(story, letter)) {
          continue;
        }
        const auto ink = QRectF(drawn_letters(story, setting.boxed, setting.photoshop_layout, letter, 1));
        const bool stands = caret.top() <= ink.top() + 1.0 && caret.bottom() >= ink.bottom() - 1.0;
        if (!stands) {
          std::cout << "  " << setting.name() << " position " << position << ": caret " << text_of(caret)
                    << ", letter " << text_of(ink) << '\n';
        }
        CHECK(stands);
      }
    }
  }
}

// A click lands on the letter drawn under it, also where a raised line stands in the band of the
// line above; clicking a caret gives its position back.
void ui_text_box_baseline_shift_clicks_hit_the_letters() {
  register_family();
  for (const auto& setting : kSettings) {
    for (const auto& story : {shifted_story(), title_story()}) {
      const auto plan = plan_of(story, setting.boxed, setting.photoshop_layout);
      const auto geometry = geometry_of(plan, setting.boxed, setting.photoshop_layout);
      for (int position = 0; position < story.text.size(); ++position) {
        if (!visible_character(story, position)) {
          continue;
        }
        const auto ink = QRectF(drawn_letters(story, setting.boxed, setting.photoshop_layout, position, 1));
        const auto hit = geometry.position_at(ink.center());
        if (hit != position && hit != position + 1) {
          std::cout << "  " << setting.name() << ": a click on '" << story.text.mid(position, 1).toStdString()
                    << "' (character " << position << ", drawn " << text_of(ink) << ") lands at " << hit << '\n';
        }
        CHECK(hit == position || hit == position + 1);
      }
      for (int position = 0; position <= story.text.size(); ++position) {
        const auto caret = geometry.caret_rect(position);
        for (const double x : {caret.left(), caret.center().x(), caret.left() + 1.5}) {
          const auto hit = geometry.position_at(QPointF(x, caret.center().y()));
          if (hit != position) {
            std::cout << "  " << setting.name() << ": the caret at " << position << " (" << text_of(caret)
                      << ") clicked at x " << x << " gives " << hit << '\n';
          }
          CHECK(hit == position);
        }
      }
      // Right of both lines, at the height of either's last letter: the end of that line.
      const auto first_end = static_cast<int>(story.text.indexOf(QLatin1Char('\n')));
      const auto last = static_cast<int>(story.text.size());
      const auto right = std::max(geometry.caret_rect(first_end).left(), geometry.caret_rect(last).left());
      for (const int end : {first_end, last}) {
        for (const double x : {right + 60.0, right + 400.0}) {
          const auto hit = geometry.position_at(QPointF(x, geometry.caret_rect(end).center().y()));
          if (hit != end) {
            std::cout << "  " << setting.name() << ": right of the text at x " << x << ", the height of position " << end
                      << " gives " << hit << '\n';
          }
          CHECK(hit == end);
        }
      }
    }
    // Just past a raised word that stands beside a shorter line's end.
    {
      const Story beside{QStringLiteral("Du\nScroll"), {{0, 3, 60, 0.0}, {3, 1, 60, 0.0}, {4, 5, 50, 50.0}}};
      const auto plan = plan_of(beside, setting.boxed, setting.photoshop_layout);
      const auto geometry = geometry_of(plan, setting.boxed, setting.photoshop_layout);
      const auto end = geometry.caret_rect(9);
      for (const double part : {0.2, 0.5, 0.8}) {
        const auto hit = geometry.position_at(QPointF(end.left() + 12.0, end.top() + part * end.height()));
        if (hit != 9) {
          std::cout << "  " << setting.name() << ": beside the raised word at " << part << " of its height gives " << hit
                    << '\n';
        }
        CHECK(hit == 9);
      }
    }
  }
}

// What the geometry answers without the rules for letters off their line. Text without a shift must
// answer this exactly.
struct PlainGeometry {
  const QTextDocument& document;
  const std::vector<patchy::ui::BoxTextLineRenderItem>& lines;

  [[nodiscard]] std::vector<QRectF> selection_rects(int start, int end) const {
    std::vector<QRectF> rects;
    for (const auto& item : lines) {
      const auto line_start = item.block_position + item.line.textStart();
      const auto from = std::max(start, line_start);
      const auto to = std::min(end, line_start + item.line.textLength());
      if (from >= to) {
        continue;
      }
      const auto start_x = item.line.cursorToX(from - item.block_position);
      const auto end_x = item.line.cursorToX(to - item.block_position);
      rects.push_back(QRectF(item.block_origin.x() + std::min(start_x, end_x), item.block_origin.y() + item.line.y(),
                             std::max<qreal>(1.0, std::abs(end_x - start_x)), item.line.height()));
    }
    return rects;
  }

  [[nodiscard]] QRectF caret_rect(int position) const {
    const auto block = document.findBlock(position);
    for (std::size_t index = 0; index < lines.size(); ++index) {
      const auto& item = lines[index];
      const auto line_start = item.block_position + item.line.textStart();
      const auto line_end = line_start + item.line.textLength();
      const bool last = index + 1 >= lines.size() || lines[index + 1].block_position != item.block_position;
      if (item.block_position != block.position() || position < line_start || (position >= line_end && !last)) {
        continue;
      }
      const auto relative = std::clamp(position - item.block_position, item.line.textStart(),
                                       item.line.textStart() + item.line.textLength());
      return QRectF(item.block_origin.x() + item.line.cursorToX(relative), item.block_origin.y() + item.line.y(), 1.0,
                    std::max<qreal>(1.0, std::ceil(std::max<qreal>(1.0, item.line.ascent()) +
                                                   std::max<qreal>(0.0, item.line.descent()))));
    }
    return {};
  }

  [[nodiscard]] int position_at(QPointF point) const {
    const auto* best = &lines.front();
    qreal best_distance = std::numeric_limits<qreal>::max();
    qreal best_horizontal = std::numeric_limits<qreal>::max();
    for (const auto& item : lines) {
      const auto top = item.block_origin.y() + item.line.y();
      const auto bottom = top + std::max<qreal>(1.0, item.line.height());
      const qreal distance = point.y() < top ? top - point.y() : point.y() > bottom ? point.y() - bottom : 0.0;
      const auto left = item.block_origin.x() + item.line.x();
      const qreal horizontal = std::max({left - point.x(), point.x() - (left + item.line.width()), 0.0});
      const auto best_baseline = best->block_origin.y() + best->line.y() + best->line.ascent();
      const bool same_row = std::abs(top + item.line.ascent() - best_baseline) < 0.01;
      if (distance < best_distance || (distance == best_distance && same_row && horizontal < best_horizontal)) {
        best_distance = distance;
        best_horizontal = horizontal;
        best = &item;
      }
    }
    // A line that wraps after a space ends in front of it.
    const auto past = best->line.textStart() + best->line.textLength();
    const bool wraps = best != &lines.back() && (best + 1)->block_position == best->block_position;
    const bool after_space =
        wraps && best->line.textLength() > 0 && document.findBlock(best->block_position).text().at(past - 1).isSpace();
    const auto relative = std::min(best->line.xToCursor(point.x() - best->block_origin.x()), past - (after_space ? 1 : 0));
    return std::clamp(best->block_position + relative, 0, std::max(0, document.characterCount() - 1));
  }
};

void ui_text_box_without_baseline_shift_edits_as_before() {
  register_family();
  const auto compare = [](const QTextDocument& document,
                          const std::vector<patchy::ui::BoxTextLineRenderItem>& lines, const std::string& name) {
    const auto geometry = patchy::ui::TextLineGeometry::from_lines(document, lines);
    const PlainGeometry plain{document, lines};
    const int last = std::max(0, document.characterCount() - 1);
    CHECK(!lines.empty());
    if (lines.empty()) {
      return;
    }
    bool same = true;
    for (int start = 0; start <= last; ++start) {
      same = same && geometry.caret_rect(start) == plain.caret_rect(start);
      for (int end = start + 1; end <= last; ++end) {
        same = same && geometry.selection_rects(start, end) == plain.selection_rects(start, end);
      }
    }
    CHECK(same);
    int points = 0;
    int moved = 0;
    for (double y = -60.0; y <= 460.0; y += 6.5) {
      for (double x = -40.0; x <= 540.0; x += 7.25) {
        ++points;
        moved += geometry.position_at(QPointF(x, y)) == plain.position_at(QPointF(x, y)) ? 0 : 1;
      }
    }
    std::cout << "  " << name << ": " << lines.size() << " lines, " << moved << " of " << points
              << " points answer differently\n";
    CHECK(moved == 0);
  };
  const Story paragraph{QStringLiteral("One two three four five six\n\nseven eight Ag"),
                        {{0, 8, 60, 0.0}, {8, 20, 30, 0.0}, {28, 1, 44, 0.0}, {29, 14, 44, 0.0}}};
  for (const auto& setting : kSettings) {
    for (const auto& story : {level_story(shifted_story()), level_story(title_story()), paragraph}) {
      const auto plan = plan_of(story, setting.boxed, setting.photoshop_layout);
      const auto& document = *plan.built.document;
      auto lines = plan.line_render_items;
      if (setting.photoshop_layout) {
        lines = patchy::ui::photoshop_text_layout_plan(document, setting.boxed).lines;
      }
      if (lines.empty()) {
        // Point text in Patchy's own layout draws through the document: its lines, where Qt put them.
        for (auto block = document.begin(); block.isValid(); block = block.next()) {
          for (int index = 0; index < block.layout()->lineCount(); ++index) {
            lines.push_back(patchy::ui::BoxTextLineRenderItem{
                block.layout()->lineAt(index), document.documentLayout()->blockBoundingRect(block).topLeft(), QRectF(),
                block.position()});
          }
        }
      }
      compare(document, lines, setting.name());
    }
  }
  // Spans that share a row (an area outline with a notch).
  auto plan = plan_of({QStringLiteral("One two three four five six seven eight nine ten eleven twelve"),
                       {{0, 62, 24, 0.0}}},
                      true, true);
  patchy::VectorPath notch;
  auto& outline = notch.subpaths.emplace_back();
  outline.closed = true;
  for (const auto& [x, y] : std::vector<std::pair<double, double>>{
           {0, 0}, {400, 0}, {400, 300}, {260, 300}, {260, 60}, {140, 60}, {140, 300}, {0, 300}}) {
    outline.anchors.push_back({x, y, x, y, x, y, false});
  }
  compare(*plan.built.document, patchy::ui::area_text_layout_plan(*plan.built.document, notch).lines, "area");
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

// Everything a session draws over its letters and takes from the pointer, on the real canvas.
struct EditingScene : Scene {
  QTransform to_document;
  bool photoshop_layout;
  Story story{shifted_story()};

  EditingScene(bool photoshop, bool slanted)
      : Scene(photoshop, shifted_runs()), to_document(QTransform::fromTranslate(60.0, 110.0)), photoshop_layout(photoshop) {
    if (slanted) {
      to_document = QTransform(1.0, 0.0, -0.2, 1.0, 90.0, 110.0);
      document().find_layer(id)->metadata()[patchy::kLayerMetadataTextTransform] = "1 0 -0.2 1 90 110";
      rerender();
    }
  }

  [[nodiscard]] QRect letter(int position, int length = 1) const {
    return drawn_letters(story, true, photoshop_layout, position, length);
  }
  [[nodiscard]] QPoint on_page(QPointF local) const { return to_document.map(local).toPoint(); }
  [[nodiscard]] QPoint on_canvas(QPointF local) const {
    return canvas->widget_position_for_document_point(on_page(local));
  }
  [[nodiscard]] QTextEdit* editor() const {
    return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  }
  // The canvas with the highlight and the caret on it.
  [[nodiscard]] QImage shown() {
    process_events_for(60);
    return page();
  }
};

// Share of `local`'s pixels that differ between two pictures of the canvas.
double changed_share(const EditingScene& scene, const QImage& before, const QImage& after, const QRectF& local) {
  int changed = 0;
  int count = 0;
  for (double y = local.top() + 0.5; y < local.bottom(); y += 1.0) {
    for (double x = local.left() + 0.5; x < local.right(); x += 1.0) {
      const auto point = scene.on_canvas(QPointF(x, y));
      if (before.rect().contains(point)) {
        ++count;
        changed += before.pixel(point) != after.pixel(point) ? 1 : 0;
      }
    }
  }
  return count == 0 ? 0.0 : static_cast<double>(changed) / count;
}

void editing_scene_follows_letters(bool slanted) {
  for (const bool photoshop_layout : {false, true}) {
    EditingScene scene(photoshop_layout, slanted);
    const std::string name = std::string(photoshop_layout ? "photoshop" : "natural") + (slanted ? " slanted" : " flat");
    // The click that opens the session, on a letter over the box's top edge.
    const auto raised = scene.letter(2);
    CHECK(raised.bottom() < 0);
    const auto layer_count = std::as_const(scene.document()).layers().size();
    auto* editor = scene.edit(scene.on_page(QRectF(raised).center()));
    if (editor == nullptr) {
      return;
    }
    CHECK(editor->toPlainText() == kStory);
    CHECK(editor->textCursor().position() == 2 || editor->textCursor().position() == 3);
    CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool() == slanted);
    const auto frame = editor->geometry();

    // The highlight covers the letters where they are, and leaves the places they left alone.
    auto cursor = editor->textCursor();
    cursor.setPosition(0);
    editor->setTextCursor(cursor);
    const auto bare = scene.shown();
    editor->selectAll();
    const auto selected = scene.shown();
    save_widget_artifact("text_box_baseline_shift_highlight_" + std::string(photoshop_layout ? "photoshop" : "natural") +
                             (slanted ? "_slanted" : "_flat"),
                         *scene.canvas);
    const std::vector<std::pair<int, int>> runs = {{0, 1}, {1, 2}, {4, 1}, {5, 2}, {8, 3}};
    for (const auto& [start, length] : runs) {
      const auto ink = scene.letter(start, length);
      const auto share = changed_share(scene, bare, selected, QRectF(ink));
      std::cout << "  " << name << ' ' << kStory.mid(start, length).toStdString() << " drawn " << text_of(ink) << ": "
                << static_cast<int>(share * 100.0) << "% highlighted\n";
      CHECK(share > 0.97);
    }
    const auto level = drawn_letters(level_story(scene.story), true, photoshop_layout, 1, 2);
    const auto raised_s = scene.letter(4);
    // Where "ug" would stand on its line, right of the "S" raised into it and above the lowered "cg".
    const QRectF empty(std::max(level.left(), raised_s.right() + 6), level.top() + 4, 12.0, 14.0);
    const auto share = changed_share(scene, bare, selected, empty);
    std::cout << "  " << name << " empty place " << text_of(empty) << ": " << static_cast<int>(share * 100.0)
              << "% highlighted\n";
    CHECK(share < 0.05);
    // Above the box, left of "ug": the highlight ends with its letters.
    const auto raised_pair = scene.letter(1, 2);
    const QRectF beside(QPointF(raised_pair.left() - 8.0, raised_pair.top()),
                        QPointF(raised_pair.left() - 5.0, std::min(raised_pair.bottom() + 14.0, -6.0)));
    CHECK(changed_share(scene, bare, selected, beside) == 0.0);

    // A real click on each letter, outside the box included, keeps the session and hits that letter.
    for (const int position : {1, 5, 0, 2, 4, 6, 9, 1}) {
      click_widget_like_a_user(*scene.canvas, scene.on_canvas(QRectF(scene.letter(position)).center()));
      process_events_for(20);
      CHECK(scene.editor() == editor);
      if (scene.editor() != editor) {
        std::cout << "  " << name << ": the click on character " << position << " ended the session\n";
        return;
      }
      const auto hit = editor->textCursor().position();
      if (hit != position && hit != position + 1) {
        std::cout << "  " << name << ": a click on character " << position << " lands at " << hit << '\n';
      }
      CHECK(hit == position || hit == position + 1);
      CHECK(!editor->textCursor().hasSelection());
    }

    // A drag from a raised letter to a lowered one, and a double click on a raised word.
    QApplication::processEvents();
    const auto from = scene.on_canvas(QPointF(scene.letter(1).left() + 2.0, scene.letter(1).center().y()));
    const auto to = scene.on_canvas(QPointF(scene.letter(6).right() - 1.0, scene.letter(6).center().y()));
    auto* target = scene.canvas->childAt(from);
    CHECK(target != nullptr);
    if (target != nullptr) {
      const QPointer<QWidget> held(target);
      process_events_for(QApplication::doubleClickInterval() + 50);
      send_mouse(*target, QEvent::MouseButtonPress, target->mapFrom(scene.canvas, from), Qt::LeftButton, Qt::LeftButton);
      send_mouse(*target, QEvent::MouseMove, target->mapFrom(scene.canvas, (from + to) / 2), Qt::NoButton, Qt::LeftButton);
      send_mouse(*target, QEvent::MouseMove, target->mapFrom(scene.canvas, to), Qt::NoButton, Qt::LeftButton);
      process_events_for(40);
      CHECK(held != nullptr);
      if (held != nullptr) {
        send_mouse(*target, QEvent::MouseButtonRelease, target->mapFrom(scene.canvas, to), Qt::LeftButton, Qt::NoButton);
      }
      CHECK(scene.editor() == editor);
      if (scene.editor() != editor) {
        return;
      }
      const auto dragged = editor->textCursor();
      std::cout << "  " << name << " drag selects " << dragged.selectionStart() << " to " << dragged.selectionEnd() << '\n';
      CHECK(dragged.selectionStart() == 1 && dragged.selectionEnd() == 7);
    }
    const auto twice = scene.on_canvas(QRectF(scene.letter(1)).center());
    target = scene.canvas->childAt(twice);
    CHECK(target != nullptr);
    if (target != nullptr) {
      process_events_for(QApplication::doubleClickInterval() + 50);
      send_double_click(*target, target->mapFrom(scene.canvas, twice));
      CHECK(scene.editor() == editor);
      if (scene.editor() != editor) {
        return;
      }
      CHECK(editor->textCursor().selectionStart() == 0 && editor->textCursor().selectionEnd() == 3);
    }

    // The caret between two raised letters is drawn there, over the box's top edge, and the input
    // method is told the same place.
    const auto flash = QApplication::cursorFlashTime();
    QApplication::setCursorFlashTime(0);
    scene.window.activateWindow();  // offscreen it is not always active, and then no caret shows
    editor->setFocus();
    CHECK(process_events_until([&] { return editor->hasFocus(); }, 3000));
    cursor = editor->textCursor();
    cursor.setPosition(10);
    editor->setTextCursor(cursor);
    const auto elsewhere = scene.shown();
    cursor.setPosition(2);
    editor->setTextCursor(cursor);
    const auto standing = scene.shown();
    const auto left_of = scene.letter(1);
    const auto right_of = scene.letter(2);
    const QRectF gap(left_of.right() - 2.0, left_of.top() + 2.0, right_of.left() - left_of.right() + 6.0,
                     left_of.height() - 4.0);
    int rows = 0;
    for (double y = gap.top(); y < gap.bottom(); y += 1.0) {
      rows += changed_share(scene, elsewhere, standing, QRectF(gap.left(), y, gap.width(), 1.0)) > 0.0 ? 1 : 0;
    }
    std::cout << "  " << name << " caret shows on " << rows << " of " << static_cast<int>(gap.height())
              << " rows beside the raised letter\n";
    CHECK(rows >= static_cast<int>(gap.height()) - 2);
    const auto spoken = editor->inputMethodQuery(Qt::ImCursorRectangle).toRect();
    const auto spoken_centre = QPointF(editor->viewport()->mapTo(scene.canvas, spoken.center()));
    const auto expected = QPointF(scene.on_canvas(QPointF(left_of.right() + 1.0, left_of.center().y())));
    CHECK(std::abs(spoken_centre.y() - expected.y()) < 25.0 && std::abs(spoken_centre.x() - expected.x()) < 12.0);
    if (slanted && photoshop_layout) {
      // Beside the unshifted "D" the caret is taller than the room over it: it shows above the corner.
      cursor.setPosition(0);
      editor->setTextCursor(cursor);
      const auto at_start = scene.shown();
      int over = 0;
      for (double y = -12.0; y < -6.0; y += 1.0) {
        over += changed_share(scene, elsewhere, at_start, QRectF(-3.0, y, 7.0, 1.0)) > 0.0 ? 1 : 0;
      }
      std::cout << "  " << name << " caret at the start shows on " << over << " of 6 rows over the box\n";
      CHECK(over >= 5);
    }
    QApplication::setCursorFlashTime(flash);

    // The box is where it was, and nothing stays on the canvas after the session.
    CHECK(editor->geometry() == frame);
    const auto drawn = scene.ink();
    scene.commit();
    CHECK(scene.ink() == drawn);
    CHECK(std::as_const(scene.document()).layers().size() == layer_count);
    CHECK(scene.canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay")) == nullptr);
  }
}

void ui_text_box_baseline_shift_flat_session_follows_the_letters() {
  editing_scene_follows_letters(false);
}

void ui_text_box_baseline_shift_slanted_session_follows_the_letters() {
  editing_scene_follows_letters(true);
}

// A superscript is a raised run too: its highlight stands on the small letter.
void ui_text_box_baseline_shift_highlight_fits_superscript() {
  register_family();
  MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var d = app.newDocument(500, 300);
    var scripts = d.addTextLayer('x2 and H2O', {font: 'Carlito', size: 48, x: 30, y: 150, box: {width: 400, height: 90}});
    scripts.name = 'Scripts';
    var run = {font: 'Carlito', size: 48};
    scripts.setTextRuns([
      Object.assign({text: 'x'}, run), Object.assign({text: '2', script: 'superscript'}, run),
      Object.assign({text: ' and H'}, run), Object.assign({text: '2', script: 'subscript'}, run),
      Object.assign({text: 'O'}, run)]);
  )JS")));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();
  const auto* scripts = layer_named(std::as_const(MainWindowTestAccess::document(window)), "Scripts");
  CHECK(scripts != nullptr);
  if (scripts == nullptr) {
    return;
  }
  const auto pixels = image_of(scripts->pixels());
  const QPoint corner(scripts->bounds().x - 30, scripts->bounds().y - 150);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto click = canvas->widget_position_for_document_point(QPoint(45, 180));
  send_mouse(*canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  process_events_for(200);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const auto rect_of = [&](int position) {
    auto cursor = editor->textCursor();
    cursor.setPosition(position);
    cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
    editor->setTextCursor(cursor);
    process_events_for(30);
    const auto rects = editor->property("patchy.previewSelectionRects").toList();
    CHECK(rects.size() == 1);
    return rects.isEmpty() ? QRect() : rects.front().toRect();
  };
  const auto full = rect_of(0);
  for (const int position : {1, 8}) {
    const auto rect = rect_of(position);
    const auto columns = rect.adjusted(2, 0, -2, 0);
    const auto ink = ink_rect(pixels.copy(QRect(columns.left() - corner.x(), 0, columns.width(), pixels.height())))
                         .translated(columns.left(), corner.y());
    std::cout << "  character " << position << ": drawn " << text_of(ink) << ", highlight " << text_of(rect)
              << ", a full-size letter's " << text_of(full) << '\n';
    CHECK(rect.top() <= ink.top() + 1 && rect.bottom() >= ink.bottom() - 1);
    CHECK(rect.height() < full.height() * 3 / 4);
    CHECK(rect.top() >= full.top() - 2);
  }
  // The baseline side of a superscript is still its own line.
  auto cursor = editor->textCursor();
  cursor.setPosition(0);
  editor->setTextCursor(cursor);
  const auto script = rect_of(1);
  click_widget_like_a_user(*editor->viewport(), QPoint(script.right() - 2, full.bottom() - 3));
  CHECK(editor->textCursor().position() == 2);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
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
      {"ui_text_box_baseline_shift_highlight_follows_letters", ui_text_box_baseline_shift_highlight_follows_letters},
      {"ui_text_box_baseline_shift_caret_stands_at_the_letters",
       ui_text_box_baseline_shift_caret_stands_at_the_letters},
      {"ui_text_box_baseline_shift_clicks_hit_the_letters", ui_text_box_baseline_shift_clicks_hit_the_letters},
      {"ui_text_box_without_baseline_shift_edits_as_before", ui_text_box_without_baseline_shift_edits_as_before},
      {"ui_text_box_baseline_shift_flat_session_follows_the_letters",
       ui_text_box_baseline_shift_flat_session_follows_the_letters},
      {"ui_text_box_baseline_shift_slanted_session_follows_the_letters",
       ui_text_box_baseline_shift_slanted_session_follows_the_letters},
      {"ui_text_box_baseline_shift_highlight_fits_superscript", ui_text_box_baseline_shift_highlight_fits_superscript},
  };
}
