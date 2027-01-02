// Letters of vertical text moved off their column by a baseline shift, a superscript or a subscript:
// raised ones stand to the right of the column, lowered ones to the left, pixel for pixel, and nothing
// else moves for it, not the columns, the other letters, the box or the layer on the page
// (docs/text-render-calibration-vertical-rtl.md, "Letters off their column"). The horizontal
// counterpart is text_box_baseline_shift_tests.cpp.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_buffer.hpp"
#include "core/vector_shape.hpp"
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
#include <QImage>
#include <QPainter>
#include <QPointer>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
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

const QString kLatin = QStringLiteral("Carlito");
const QString kJapanese = QStringLiteral("Noto Sans JP");

void register_families() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file : {"carlito/Carlito-Regular.ttf", "carlito/Carlito-Bold.ttf",
                             "noto_sans_jp/NotoSansJP-Regular.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
}

struct StyledRun {
  int start{0};
  int length{0};
  double size{60.0};
  double shift{0.0};
  int script{0};  // 1 superscript, 2 subscript
  double horizontal_scale{1.0};
  double vertical_scale{1.0};
};

enum class Kind { Upright, Rotated, Japanese };
enum class Flow { Point, Box, Area };
constexpr std::array<Kind, 3> kKinds = {Kind::Upright, Kind::Rotated, Kind::Japanese};
constexpr std::array<Flow, 3> kFlows = {Flow::Point, Flow::Box, Flow::Area};

std::string name_of(Kind kind) {
  return kind == Kind::Upright ? "upright" : kind == Kind::Rotated ? "rotated" : "japanese";
}
std::string name_of(Flow flow) {
  return flow == Flow::Point ? "point" : flow == Flow::Box ? "box" : "area";
}

struct Story {
  QString text;
  std::vector<StyledRun> runs;
  Kind kind{Kind::Upright};
};

// Two columns of a 72 px pitch. "ug" stands right of the first column (past a box's side), "S" beside
// the first column, "cg" left of the second, "D" and "end" stay in their columns.
Story shifted_story(Kind kind = Kind::Upright) {
  const auto text = kind == Kind::Japanese ? QString::fromUtf8("\xe6\x9d\xb1\xe4\xba\xac\xe9\x83\xbd\n\xe5\xa4\xa7"
                                                               "\xe9\x98\xaa\xe5\xba\x9c \xe5\xa4\xa9\xe6\xba\x80")
                                           : QStringLiteral("Dug\nScg en");
  return {text, {{0, 1, 60, 0.0}, {1, 3, 60, 70.0}, {4, 1, 60, 30.0}, {5, 2, 60, -52.0}, {7, 3, 60, 0.0}}, kind};
}

Story level_story(Story story) {
  for (auto& run : story.runs) {
    run.shift = 0.0;
    run.script = 0;
  }
  return story;
}

QString run_line(const StyledRun& run, int start, int length, Kind kind, const QString& color) {
  patchy::ui::TextCharacterStyles styles;
  styles.baseline = run.script;
  return QStringLiteral("\n%1\t%2\t%3\t0\t0\t%4\t%5\tauto\t0\t")
             .arg(start)
             .arg(length)
             .arg(QString::number(run.size, 'g', 17), color,
                  QString::fromLatin1((kind == Kind::Japanese ? kJapanese : kLatin).toUtf8().toPercentEncoding())) +
         QStringLiteral("%1\t%2\t0\t\t0\t%3\t%4\t%5")
             .arg(QString::number(run.horizontal_scale, 'g', 17), QString::number(run.vertical_scale, 'g', 17),
                  kind == Kind::Rotated ? QStringLiteral("2") : QStringLiteral("0"),
                  QString::number(run.shift, 'g', 17), patchy::ui::serialize_text_character_styles(styles));
}

// The runs, with [red_start, red_start + red_length) in red.
QString runs_text(const Story& story, int red_start = 0, int red_length = 0) {
  auto text = QStringLiteral("v9");
  for (const auto& run : story.runs) {
    const int end = run.start + run.length;
    for (int from = run.start; from < end;) {
      const bool red = from >= red_start && from < red_start + red_length;
      const int to = std::min(end, red ? red_start + red_length : (from < red_start ? red_start : end));
      text += run_line(run, from, to - from, story.kind, red ? QStringLiteral("#ff0000") : QStringLiteral("#000000"));
      from = to;
    }
  }
  return text;
}

constexpr int kBoxWidth = 300;
constexpr int kBoxHeight = 400;

patchy::VectorPath area_outline() {
  patchy::VectorPath path;
  auto& outline = path.subpaths.emplace_back();
  outline.closed = true;
  for (const auto& [x, y] : std::vector<std::pair<double, double>>{{0, 0}, {300, 0}, {300, 380}, {40, 380}}) {
    outline.anchors.push_back({x, y, x, y, x, y, false});
  }
  return path;
}

patchy::ui::TextToolSettings settings_of(const Story& story, Flow flow) {
  patchy::ui::TextToolSettings settings;
  settings.text = story.text;
  settings.family = story.kind == Kind::Japanese ? kJapanese : kLatin;
  settings.size = 60;
  settings.boxed = flow != Flow::Point;
  settings.box_width = kBoxWidth;
  settings.box_height = kBoxHeight;
  settings.vertical = true;
  if (flow == Flow::Area) {
    settings.area = area_outline();
  }
  return settings;
}

patchy::ui::TextRenderPlan plan_of(const Story& story, Flow flow) {
  return patchy::ui::build_text_render_plan(settings_of(story, flow), Qt::black, kBoxWidth, QString(), runs_text(story),
                                            std::nullopt, 1.0, QTransform(), 1.0);
}

patchy::ui::TextLineGeometry geometry_of(const patchy::ui::TextRenderPlan& plan) {
  return patchy::ui::TextLineGeometry::from_vertical_plan(*plan.built.document, plan.vertical_plan);
}

QImage image_of(const patchy::PixelBuffer& pixels) {
  return patchy::ui::qimage_from_pixel_buffer(pixels).convertToFormat(QImage::Format_RGBA8888);
}

template <typename Accept>
QRect ink_rect(const QImage& image, Accept accept) {
  QRect ink;
  for (int y = 0; y < image.height(); ++y) {
    const auto* row = image.constScanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      if (accept(row + x * 4)) {
        ink = ink.isNull() ? QRect(x, y, 1, 1) : ink.united(QRect(x, y, 1, 1));
      }
    }
  }
  return ink;
}

bool is_ink(const uchar* pixel) {
  return pixel[3] != 0;
}

bool is_red_ink(const uchar* pixel) {
  return pixel[0] > 100 && pixel[3] > 60;
}

// Where [start, start + length) is drawn, in text-local pixels, from the pixels and not the layout.
QRect drawn_letters(const Story& story, Flow flow, int start, int length = 1) {
  const auto rendered = patchy::ui::render_text_pixels_with_local_rect(
      settings_of(story, flow), Qt::black, kBoxWidth, QString(), runs_text(story, start, length));
  const auto ink = ink_rect(image_of(rendered.pixels), is_red_ink);
  return ink.isNull() ? ink : ink.translated(rendered.local_rect.topLeft().toPoint());
}

std::string text_of(const QRect& rect) {
  return std::to_string(rect.left()) + "," + std::to_string(rect.top()) + " " + std::to_string(rect.width()) + "x" +
         std::to_string(rect.height());
}

std::string text_of(const QRectF& rect) {
  return text_of(rect.toAlignedRect());
}

bool visible_character(const Story& story, int position) {
  return position >= 0 && position < story.text.size() && !story.text.at(position).isSpace();
}

double shift_at(const Story& story, int position) {
  for (const auto& run : story.runs) {
    if (position >= run.start && position < run.start + run.length) {
      return run.shift;
    }
  }
  return 0.0;
}

// ---- Drawing ----

// Each letter stands its shift beside where it stands without one, whole, whatever it is.
void ui_vertical_baseline_shift_moves_letters_sideways() {
  register_families();
  for (const auto kind : kKinds) {
    for (const auto flow : kFlows) {
      const auto story = shifted_story(kind);
      const auto level = level_story(story);
      for (int position = 0; position < story.text.size(); ++position) {
        if (!visible_character(story, position)) {
          continue;
        }
        const auto before = drawn_letters(level, flow, position);
        const auto after = drawn_letters(story, flow, position);
        const auto wanted = before.translated(static_cast<int>(shift_at(story, position)), 0);
        if (before.isEmpty() || after != wanted) {
          std::cout << "  " << name_of(kind) << ' ' << name_of(flow) << " character " << position << ": in the column "
                    << text_of(before) << ", shifted " << shift_at(story, position) << " drawn " << text_of(after)
                    << ", expected " << text_of(wanted) << '\n';
        }
        CHECK(!before.isEmpty() && after == wanted);
      }
      if (flow == Flow::Box) {
        CHECK(drawn_letters(story, flow, 1, 2).right() > kBoxWidth);
      }
    }
  }
  // Neither the size nor the scales change the distance.
  const auto left_at = [](double shift) {
    const Story story{QStringLiteral("Dug"), {{0, 1, 60, 0.0}, {1, 2, 40, shift, 0, 1.5, 0.75}}};
    return drawn_letters(story, Flow::Point, 1, 2).left();
  };
  CHECK(left_at(37.0) - left_at(0.0) == 37);
  CHECK(left_at(0.0) - left_at(-23.0) == 23);
}

// Columns, letters along them, wrapping, the anchor and the box are those of the text without shifts.
void ui_vertical_baseline_shift_keeps_the_columns_in_place() {
  register_families();
  for (const auto kind : kKinds) {
    for (const auto flow : kFlows) {
      const auto story = shifted_story(kind);
      const auto shifted = plan_of(story, flow);
      const auto level = plan_of(level_story(story), flow);
      const auto& columns = shifted.vertical_plan.columns;
      const auto& level_columns = level.vertical_plan.columns;
      CHECK(shifted.vertical_plan.has_shifted_letters() && !level.vertical_plan.has_shifted_letters());
      CHECK(shifted.vertical_plan.anchor == level.vertical_plan.anchor);
      CHECK(shifted.vertical_plan.cell_rect == level.vertical_plan.cell_rect);
      CHECK(shifted.hidden_lines == level.hidden_lines);
      CHECK(columns.size() == level_columns.size());
      if (columns.size() != level_columns.size()) {
        continue;
      }
      for (std::size_t index = 0; index < columns.size(); ++index) {
        CHECK(columns[index].axis == level_columns[index].axis && columns[index].em == level_columns[index].em);
        CHECK(columns[index].cells.size() == level_columns[index].cells.size());
        for (std::size_t cell = 0; cell < std::min(columns[index].cells.size(), level_columns[index].cells.size());
             ++cell) {
          CHECK(columns[index].cells[cell].top == level_columns[index].cells[cell].top);
          CHECK(columns[index].cells[cell].advance == level_columns[index].cells[cell].advance);
        }
      }
      // The raster makes room at the sides only.
      std::cout << "  " << name_of(kind) << ' ' << name_of(flow) << ": raster " << text_of(level.local_rect) << " -> "
                << text_of(shifted.local_rect) << '\n';
      CHECK(shifted.local_rect.top() == level.local_rect.top() && shifted.local_rect.bottom() == level.local_rect.bottom());
      CHECK(shifted.local_rect.right() > level.local_rect.right());
      CHECK(shifted.local_rect.contains(level.local_rect));
      CHECK(shifted.local_rect.left() == std::floor(shifted.local_rect.left()));
    }
  }
  // A letter shifted into the frame does not bring back its hidden column.
  auto settings = settings_of(shifted_story(), Flow::Box);
  settings.box_width = 65;
  const Story far{QStringLiteral("Dug\nScg"), {{0, 4, 60, 0.0}, {4, 3, 60, 80.0}}};
  const auto plan = patchy::ui::build_text_render_plan(settings, Qt::black, 65, QString(), runs_text(far), std::nullopt,
                                                       1.0, QTransform(), 1.0);
  CHECK(plan.vertical_plan.has_shifted_letters() == false && plan.vertical_plan.columns.size() == 1U);
}

// Text without a shift keeps its raster, and a layer of it nothing new.
void ui_vertical_text_without_baseline_shift_is_unchanged() {
  register_families();
  for (const auto kind : kKinds) {
    const auto story = level_story(shifted_story(kind));
    const auto point = plan_of(story, Flow::Point);
    const auto& cells = point.vertical_plan.cell_rect;
    CHECK(point.local_rect == QRectF(0.0, 0.0, cells.right() + 15.0, cells.bottom() + 15.0));  // the bleed: 60 / 4
    CHECK(cells.left() == 15.0 && cells.top() == 15.0);
    const auto box = plan_of(story, Flow::Box);
    // The em box of a box's first column reaches past its side: Photoshop puts the middle nearer to it.
    const auto inset = 60.0 * (kind == Kind::Japanese ? 0.4295 : 0.37354);
    const auto right = box.vertical_plan.cell_rect.right();
    CHECK(std::abs(right - (kBoxWidth - inset + 30.0)) < 0.05);
    CHECK(box.local_rect == QRectF(0.0, 0.0, right + 15.0, kBoxHeight + 15.0));
  }
  MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var d = app.newDocument(400, 400);
    var t = d.addTextLayer('Dug\nScg', {font: 'Carlito', x: 250, y: 40, orientation: 'vertical'});
    t.name = 'Title';
  )JS")));
  const auto* title = layer_named(std::as_const(MainWindowTestAccess::document(window)), "Title");
  CHECK(title != nullptr);
  if (title != nullptr) {
    CHECK(!title->metadata().contains(patchy::kLayerMetadataTextVerticalAnchor));
    CHECK(!title->metadata().contains(patchy::kLayerMetadataTextTransform));
  }
}

// Photoshop 2027, measured at 32, 40, 48 and 64 px: a script takes 58.3% of the size along the column
// and moves a third of it across; an upright one then sits half that further left.
void ui_vertical_scripts_stand_where_photoshop_draws_them() {
  register_families();
  for (const auto kind : kKinds) {
    for (const int script : {1, 2}) {
      for (const double horizontal_scale : {1.0, 1.5}) {
        auto story = level_story(shifted_story(kind));
        story.runs = {{0, 1, 60, 0.0}, {1, 1, 60, 0.0, script, horizontal_scale, 1.0}, {2, 8, 60, 0.0}};
        const auto plan = plan_of(story, Flow::Point);
        const auto level = plan_of(level_story(story), Flow::Point);
        const auto& cells = plan.vertical_plan.columns.front().cells;
        const auto& level_cells = level.vertical_plan.columns.front().cells;
        CHECK(cells.size() == 3U);
        if (cells.size() != 3U) {
          continue;
        }
        const auto sideways = (script == 1 ? 1.0 : -1.0) * 0.333 * 60.0 * horizontal_scale;
        const auto wanted = kind == Kind::Rotated ? sideways : sideways - 0.1665 * 60.0 * horizontal_scale;
        std::cout << "  " << name_of(kind) << (script == 1 ? " superscript" : " subscript") << " x" << horizontal_scale
                  << ": shift " << cells[1].shift << " (" << wanted << "), advance " << cells[1].advance << '\n';
        CHECK(std::abs(cells[1].shift - wanted) < 0.05);
        CHECK(cells[0].shift == 0.0 && cells[2].shift == 0.0);
        if (kind != Kind::Rotated) {
          CHECK(std::abs(cells[1].advance - 0.583 * 60.0) < 0.05);
        } else {
          CHECK(std::abs(cells[1].advance - 0.583 * level_cells[1].advance) < 1.0);
        }
        CHECK(cells[2].top == cells[1].top + cells[1].advance);
        CHECK(plan.vertical_plan.columns.front().em == level.vertical_plan.columns.front().em);
        CHECK(plan.vertical_plan.columns.back().axis == level.vertical_plan.columns.back().axis);
        // Smaller, and drawn on that side.
        const auto small = QRectF(drawn_letters(story, Flow::Point, 1));
        const auto full = QRectF(drawn_letters(level_story(story), Flow::Point, 1));
        CHECK(small.height() < 0.7 * full.height() && std::abs(small.center().x() - full.center().x() - wanted) < 6.0);
      }
    }
  }
  // Its own baseline shift comes on top.
  const Story both{QStringLiteral("Dug"), {{0, 1, 60, 0.0}, {1, 1, 60, 25.0, 1}, {2, 1, 60, 0.0}}};
  const Story script_only{QStringLiteral("Dug"), {{0, 1, 60, 0.0}, {1, 1, 60, 0.0, 1}, {2, 1, 60, 0.0}}};
  CHECK(std::abs(plan_of(both, Flow::Point).vertical_plan.columns.front().cells[1].shift -
                 plan_of(script_only, Flow::Point).vertical_plan.columns.front().cells[1].shift - 25.0) < 1e-6);
}

// ---- The highlight, the caret and clicks ----

void ui_vertical_baseline_shift_highlight_and_caret_follow_letters() {
  register_families();
  for (const auto kind : kKinds) {
    for (const auto flow : kFlows) {
      const auto story = shifted_story(kind);
      const auto plan = plan_of(story, flow);
      const auto geometry = geometry_of(plan);
      const auto level = plan_of(level_story(story), flow);
      const auto level_geometry = geometry_of(level);
      const auto name = name_of(kind) + ' ' + name_of(flow);
      // One strip for neighbours with the same shift: "D", "ug", "S", "cg", " en".
      const auto all = geometry.selection_rects(0, static_cast<int>(story.text.size()));
      CHECK(all.size() == 5U);
      for (const auto& [start, length] : std::vector<std::pair<int, int>>{{0, 1}, {1, 2}, {4, 1}, {5, 2}, {8, 2}}) {
        const auto ink = QRectF(drawn_letters(story, flow, start, length));
        const auto rects = geometry.selection_rects(start, start + length);
        CHECK(rects.size() == 1U && !ink.isEmpty());
        if (rects.size() != 1U) {
          continue;
        }
        const auto& rect = rects.front();
        const bool covers = rect.left() <= ink.left() + 3.0 && rect.right() >= ink.right() - 3.0 &&
                            rect.top() <= ink.top() + 9.0 && rect.bottom() >= ink.bottom() - 9.0;
        if (!covers || rect.width() > 60.5) {
          std::cout << "  " << name << " characters " << start << "+" << length << ": drawn " << text_of(ink)
                    << ", highlight " << text_of(rect) << '\n';
        }
        CHECK(covers);
        CHECK(rect.width() <= 60.5);
        CHECK(std::any_of(all.begin(), all.end(), [&](const QRectF& whole) {
          return std::abs(whole.left() - rect.left()) < 0.01 && std::abs(whole.width() - rect.width()) < 0.01 &&
                 whole.top() <= rect.top() + 0.01 && whole.bottom() >= rect.bottom() - 0.01;
        }));
      }
      for (int position = 0; position <= story.text.size(); ++position) {
        const bool column_start = position == 0 || story.text.at(position - 1) == QLatin1Char('\n');
        const int letter = column_start ? position : position - 1;
        const auto caret = geometry.caret_rect(position);
        const auto in_column = level_geometry.caret_rect(position);
        CHECK(caret.top() == in_column.top() && caret.height() == in_column.height());
        const auto wanted = in_column.left() + shift_at(story, letter);
        if (std::abs(caret.left() - wanted) > 0.01) {
          std::cout << "  " << name << " position " << position << ": caret " << text_of(caret) << ", without shifts "
                    << text_of(in_column) << '\n';
        }
        CHECK(std::abs(caret.left() - wanted) <= 0.01 && caret.width() == in_column.width());
        const auto axis = geometry.column_axis_at(position);
        CHECK(axis.has_value() && level_geometry.column_axis_at(position) == axis);
      }
      CHECK(geometry.shifted_letter_rects().size() == 3U);
      CHECK(level_geometry.shifted_letter_rects().empty());
    }
  }
}

void ui_vertical_baseline_shift_clicks_hit_the_letters() {
  register_families();
  for (const auto kind : kKinds) {
    for (const auto flow : kFlows) {
      const auto story = shifted_story(kind);
      const auto plan = plan_of(story, flow);
      const auto geometry = geometry_of(plan);
      const auto name = name_of(kind) + ' ' + name_of(flow);
      for (int position = 0; position < story.text.size(); ++position) {
        if (!visible_character(story, position)) {
          continue;
        }
        const auto ink = QRectF(drawn_letters(story, flow, position));
        const auto hit = geometry.position_at(ink.center());
        if (hit != position && hit != position + 1) {
          std::cout << "  " << name << ": a click on character " << position << " (" << text_of(ink) << ") lands at "
                    << hit << '\n';
        }
        CHECK(hit == position || hit == position + 1);
      }
      for (int position = 0; position <= story.text.size(); ++position) {
        const auto caret = geometry.caret_rect(position);
        for (const double y : {caret.top(), caret.center().y(), caret.top() + 1.5}) {
          const auto hit = geometry.position_at(QPointF(caret.center().x(), y));
          if (hit != position) {
            std::cout << "  " << name << ": the caret at " << position << " (" << text_of(caret) << ") clicked at y "
                      << y << " gives " << hit << '\n';
          }
          CHECK(hit == position);
        }
      }
    }
  }
  // Where letters of two columns overlap, the one whose middle is nearer has the click, and of two
  // as near the earlier column's.
  const Story over{QStringLiteral("AB\nCD"), {{0, 3, 60, 0.0}, {3, 2, 60, 60.0}}};
  const auto plan = plan_of(over, Flow::Point);
  const auto geometry = geometry_of(plan);
  const auto axis = geometry.column_axis_at(0).value_or(0.0);
  const auto y = plan.vertical_plan.columns.front().cells.front().top + 20.0;
  CHECK(geometry.position_at(QPointF(axis + 10.0, y)) == 0);
  CHECK(geometry.position_at(QPointF(axis - 10.0, y)) == 3);
  CHECK(geometry.position_at(QPointF(axis - 6.0, y)) == 0);
}

// What the geometry answers without the rules for letters off their column.
struct PlainColumns {
  const QTextDocument& document;
  const patchy::ui::VerticalTextLayoutPlan& plan;

  [[nodiscard]] QRectF caret_rect(int position) const {
    const auto* target = &plan.columns.back();
    for (const auto& column : plan.columns) {
      if (position >= column.start && (position < column.end || (position == column.end && column.last_in_block))) {
        target = &column;
        break;
      }
    }
    double y = target->top;
    for (const auto& cell : target->cells) {
      if (position < cell.position + cell.length) {
        y = cell.top;
        break;
      }
      y = cell.top + cell.advance;
    }
    return QRectF(target->axis - target->em / 2.0, y, std::max(1.0, target->em), 1.0);
  }

  [[nodiscard]] std::vector<QRectF> selection_rects(int start, int end) const {
    std::vector<QRectF> rects;
    for (const auto& column : plan.columns) {
      std::optional<double> top;
      double bottom = 0.0;
      for (const auto& cell : column.cells) {
        if (cell.position + cell.length <= start || cell.position >= end) {
          continue;
        }
        top = top.value_or(cell.top);
        bottom = cell.top + cell.advance;
      }
      if (top.has_value()) {
        rects.push_back(QRectF(column.axis - column.em / 2.0, *top, std::max(1.0, column.em), std::max(1.0, bottom - *top)));
      }
    }
    return rects;
  }

  [[nodiscard]] int position_at(QPointF point) const {
    const auto* best = &plan.columns.front();
    qreal best_distance = std::numeric_limits<qreal>::max();
    for (const auto& column : plan.columns) {
      const auto half = std::max(column.em, column.leading) / 2.0;
      const auto distance = std::max({column.axis - half - point.x(), point.x() - column.axis - half, 0.0});
      if (distance < best_distance) {
        best_distance = distance;
        best = &column;
        if (distance == 0.0) {
          break;
        }
      }
    }
    const auto last = std::max(0, document.characterCount() - 1);
    for (const auto& cell : best->cells) {
      if (point.y() < cell.top + cell.advance / 2.0) {
        return std::clamp(cell.position, 0, last);
      }
    }
    if (!best->last_in_block && !best->cells.empty() && best->cells.back().space) {
      return std::clamp(best->cells.back().position, 0, last);  // in front of the space it wraps after
    }
    return std::clamp(best->end, 0, last);
  }
};

void ui_vertical_text_without_baseline_shift_edits_as_before() {
  register_families();
  const Story paragraph{QStringLiteral("One two three\n\nfour Ag"), {{0, 4, 60, 0.0}, {4, 11, 30, 0.0}, {15, 7, 44, 0.0}}};
  for (const auto flow : kFlows) {
    for (const auto& story : {level_story(shifted_story()), level_story(shifted_story(Kind::Rotated)),
                              level_story(shifted_story(Kind::Japanese)), paragraph}) {
      const auto plan = plan_of(story, flow);
      const auto geometry = geometry_of(plan);
      const PlainColumns plain{*plan.built.document, plan.vertical_plan};
      const int last = std::max(0, plan.built.document->characterCount() - 1);
      bool same = true;
      for (int start = 0; start <= last; ++start) {
        same = same && geometry.caret_rect(start) == plain.caret_rect(start);
        for (int end = start + 1; end <= last; ++end) {
          same = same && geometry.selection_rects(start, end) == plain.selection_rects(start, end);
        }
      }
      CHECK(same);
      int moved = 0;
      for (double y = -60.0; y <= 460.0; y += 6.5) {
        for (double x = -80.0; x <= 400.0; x += 7.25) {
          moved += geometry.position_at(QPointF(x, y)) == plain.position_at(QPointF(x, y)) ? 0 : 1;
        }
      }
      if (moved != 0 || !same) {
        std::cout << "  " << name_of(flow) << ": " << moved << " points answer differently\n";
      }
      CHECK(moved == 0);
    }
  }
}

// ---- Layers and sessions ----

// Where the text stands on the page: its ink, and the "D" (or the first letter), which has no shift.
struct Placed {
  QRect ink;
  QRect first_letter;
  bool operator==(const Placed&) const = default;
};

std::string text_of(const Placed& placed) {
  return "ink " + text_of(placed.ink) + " D at " + text_of(placed.first_letter);
}

struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};
  patchy::LayerId id{};
  Story story;
  Flow flow{Flow::Point};

  // Point text anchored at 300, 90; a box or area of kBoxWidth by kBoxHeight at 120, 60. The first
  // letter is blue, so it is found among the others.
  Scene(Flow text_flow, Story text) : story(std::move(text)), flow(text_flow) {
    register_families();
    show_window(window);
    window.resize(1200, 900);
    CHECK(run_script(window, QStringLiteral(R"JS(
      var d = app.newDocument(620, 620);
      var t = d.addTextLayer('%1', {font: 'Carlito', size: 60, x: %2, y: %3, color: '#000000',
                                    orientation: 'vertical'%4});
      t.name = 'Title';
    )JS")
                                 .arg(QString(story.text).replace(QLatin1Char('\n'), QStringLiteral("\\n")))
                                 .arg(flow == Flow::Point ? 300 : 120)
                                 .arg(flow == Flow::Point ? 90 : 60)
                                 .arg(flow == Flow::Point ? QString()
                                                          : QStringLiteral(", box: {width: %1, height: %2}")
                                                                .arg(kBoxWidth)
                                                                .arg(kBoxHeight))));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    const auto* title = layer_named(std::as_const(document()), "Title");
    CHECK(title != nullptr);
    id = title->id();
    set_runs(story);
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer() { return *std::as_const(document()).find_layer(id); }

  [[nodiscard]] static Placed placed(const patchy::PixelBuffer& pixels, const patchy::Rect& bounds) {
    const auto image = image_of(pixels);
    const auto blue = [](const uchar* pixel) { return pixel[2] > 100 && pixel[3] > 60; };
    const QPoint corner(bounds.x, bounds.y);
    return {ink_rect(image, is_ink).translated(corner), ink_rect(image, blue).translated(corner)};
  }
  [[nodiscard]] Placed ink() { return placed(layer().pixels(), layer().bounds()); }

  [[nodiscard]] static QString blue_first(const Story& story) {
    auto runs = runs_text(story, 0, 1);
    return runs.replace(QStringLiteral("#ff0000"), QStringLiteral("#0000ff"));
  }

  void set_runs(const Story& changed) {
    story = changed;
    document().find_layer(id)->metadata()[patchy::kLayerMetadataTextRuns] = blue_first(changed).toStdString();
    rerender();
  }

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

  [[nodiscard]] QTextEdit* editor() const {
    return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  }

  QTextEdit* open() {
    require_action(window, "toolTypeAction")->trigger();
    MainWindowTestAccess::edit_text_layer(window, id);
    settle();
    (void)wait_for_text_editor_settled(*canvas, 3000);
    settle();
    CHECK(editor() != nullptr);
    return editor();
  }

  void commit() {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    CHECK(editor() == nullptr);
    settle();
  }

  // What the open session shows for the text.
  [[nodiscard]] std::optional<Placed> preview() {
    (void)wait_for_text_editor_settled(*canvas, 3000);
    settle();
    const auto value = editor()->property("patchy.textPreviewLayerId");
    const auto* shown =
        value.isValid() ? std::as_const(document()).find_layer(static_cast<patchy::LayerId>(value.toULongLong())) : nullptr;
    CHECK(shown != nullptr);
    return shown == nullptr ? std::nullopt : std::optional<Placed>(placed(shown->pixels(), shown->bounds()));
  }

  // Raises [start, end) in the open session, as the Character panel does.
  void shift_letters(int start, int end, double shift) {
    QTextCursor cursor(editor()->document());
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    QTextCharFormat format;
    format.setProperty(patchy::ui::kTextBaselineShiftFormatProperty, shift * canvas->zoom());
    cursor.mergeCharFormat(format);
    settle();
  }

  void save_and_reopen(const char* name) {
    const auto path =
        QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/vertical-shift-%1.psd").arg(QLatin1String(name)));
    QDir().mkpath(QStringLiteral("test-artifacts"));
    CHECK(run_script(window, QStringLiteral("app.activeDocument.saveAs('%1'); app.open('%1');").arg(path)));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    const auto* title = layer_named(std::as_const(document()), "Title");
    CHECK(title != nullptr);
    id = title->id();
    settle();
  }

  // The canvas without the editor's own chrome.
  [[nodiscard]] QImage page() {
    settle();
    return canvas->grab().toImage().convertToFormat(QImage::Format_RGBA8888);
  }

  // The PSD anchor of the saved layer and Photoshop's bounds around it.
  [[nodiscard]] QPointF saved_anchor() {
    const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document()));
    const auto* saved = layer_named(reopened, "Title");
    CHECK(saved != nullptr);
    const auto transform =
        saved == nullptr ? std::nullopt
                         : patchy::parse_layer_affine_transform(saved->metadata().at(patchy::kLayerMetadataPsdTextTransform));
    CHECK(transform.has_value());
    return transform.has_value() ? QPointF((*transform)[4], (*transform)[5]) : QPointF();
  }
};

void check_same(const Placed& actual, const Placed& wanted, const std::string& what) {
  if (!(actual == wanted)) {
    std::cout << "  " << what << ": " << text_of(actual) << ", expected " << text_of(wanted) << '\n';
  }
  CHECK(actual == wanted);
}

// The layer, an open session, its commit, Undo, a saved PSD and a session on the reopened file agree
// on the letters and on where the column is.
void ui_vertical_baseline_shift_session_commit_undo_and_psd() {
  for (const auto flow : {Flow::Point, Flow::Box}) {
    const auto name = name_of(flow);
    Scene scene(flow, level_story(shifted_story()));
    const auto level = scene.ink();
    scene.set_runs(shifted_story());
    const auto drawn = scene.ink();
    std::cout << "  " << name << " level " << text_of(level) << ", shifted " << text_of(drawn) << '\n';
    CHECK(drawn.first_letter == level.first_letter);
    CHECK(drawn.ink.right() > level.ink.right() + 30);

    // An unchanged session shows and applies the same thing, with no History step.
    if (scene.open() == nullptr) {
      return;
    }
    check_same(scene.preview().value_or(Placed{}), drawn, name + " session");
    save_widget_artifact("vertical_baseline_shift_session_" + name, *scene.canvas);
    scene.commit();
    check_same(scene.ink(), drawn, name + " applied");
    const auto undo_depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
    if (scene.open() == nullptr) {
      return;
    }
    scene.commit();
    check_same(scene.ink(), drawn, name + " applied again");
    CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == undo_depth);

    // Another column, and Undo.
    const auto rest = scene.page();
    auto* editor = scene.open();
    if (editor == nullptr) {
      return;
    }
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(QStringLiteral("\nn"));
    const auto typed = scene.preview().value_or(Placed{});
    CHECK(typed.first_letter == drawn.first_letter && typed.ink.right() == drawn.ink.right());
    scene.commit();
    check_same(scene.ink(), typed, name + " typed");
    MainWindowTestAccess::undo(scene.window);
    check_same(scene.ink(), drawn, name + " undone");
    require_action_by_text(scene.window, QStringLiteral("Type"))->trigger();
    require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
    CHECK(scene.page() == rest);

    // The file: Photoshop's anchor is the unshifted text's, and the reopened layer edits in place.
    const auto anchor = scene.saved_anchor();
    std::cout << "  " << name << " anchor " << anchor.x() << ',' << anchor.y() << '\n';
    if (flow == Flow::Point) {
      CHECK(anchor == QPointF(300.0, 90.0));
    }
    scene.save_and_reopen(name.c_str());
    check_same(scene.ink(), drawn, name + " reopened");
    CHECK(QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataTextRuns)).contains(QLatin1String("70")));
    CHECK(scene.saved_anchor() == anchor);  // saved again without an edit
    if (scene.open() == nullptr) {
      return;
    }
    check_same(scene.preview().value_or(Placed{}), drawn, name + " reopened session");
    scene.commit();
    check_same(scene.ink(), drawn, name + " reopened and applied");
    CHECK(scene.saved_anchor() == anchor);
    editor = scene.open();
    if (editor == nullptr) {
      return;
    }
    scene.shift_letters(5, 7, -90.0);
    scene.commit();
    const auto further = scene.ink();
    CHECK(further.first_letter == drawn.first_letter && further.ink.right() == drawn.ink.right());
    CHECK(further.ink.left() == drawn.ink.left() - 38);
    CHECK(scene.saved_anchor() == anchor);
  }
}

// A file Patchy saved before it drew these letters aside shows them in their column. The first edit
// draws them where they belong, and the column stays.
void ui_vertical_baseline_shift_old_file_keeps_its_column() {
  for (const auto flow : {Flow::Point, Flow::Box}) {
    Scene scene(flow, level_story(shifted_story()));
    const auto level = scene.ink();
    // The level raster with the shifted runs.
    scene.document().find_layer(scene.id)->metadata()[patchy::kLayerMetadataTextRuns] =
        Scene::blue_first(shifted_story()).toStdString();
    scene.save_and_reopen((name_of(flow) + "-old").c_str());
    check_same(scene.ink(), level, name_of(flow) + " old file");
    if (scene.open() == nullptr) {
      return;
    }
    const auto shown = scene.preview().value_or(Placed{});
    std::cout << "  " << name_of(flow) << " old " << text_of(level) << ", edited " << text_of(shown) << '\n';
    CHECK(shown.first_letter == level.first_letter);
    CHECK(shown.ink.right() > level.ink.right() + 30);
    scene.commit();
    check_same(scene.ink(), shown, name_of(flow) + " old file applied");
  }
}

// Photoshop draws the columns of a box some pixels right of where Patchy lays them out, and an edit
// here keeps them there. So does the next edit, after a save, instead of falling back to the frame.
void ui_vertical_baseline_shift_box_from_a_file_stays_in_place() {
  Scene scene(Flow::Box, shifted_story());
  scene.save_and_reopen("box-beside-its-frame");
  auto* layer = scene.document().find_layer(scene.id);
  auto bounds = layer->bounds();
  bounds.x += 5;
  layer->set_bounds(bounds);
  const auto before = scene.ink();
  auto* editor = scene.open();
  if (editor == nullptr) {
    return;
  }
  editor->moveCursor(QTextCursor::End);
  editor->insertPlainText(QStringLiteral("n"));
  const auto typed = scene.preview().value_or(Placed{});
  std::cout << "  box beside its frame " << text_of(before) << ", typed " << text_of(typed) << '\n';
  CHECK(typed.first_letter == before.first_letter);
  CHECK(typed.ink.right() == before.ink.right());
  scene.commit();
  check_same(scene.ink(), typed, "box beside its frame, applied");
}

// Raising and lowering letters moves them alone: in a layer made here, in one from a file, and in one
// under a turn and a scale.
void ui_vertical_baseline_shift_edits_leave_the_column() {
  struct Case {
    const char* name;
    bool from_file;
    const char* transform;
    const char* alignment;
  };
  for (const auto& test : {Case{"native", false, nullptr, "left"}, Case{"native centred", false, nullptr, "center"},
                           Case{"file", true, nullptr, "left"}, Case{"file centred", true, nullptr, "center"},
                           Case{"turned", false, "0 1 -1 0 420 60", "left"}}) {
    Scene scene(Flow::Point, level_story(shifted_story()));
    auto& metadata = scene.document().find_layer(scene.id)->metadata();
    if (test.transform != nullptr) {
      metadata[patchy::kLayerMetadataTextTransform] = test.transform;
    }
    if (QLatin1String(test.alignment) == QLatin1String("center")) {
      metadata[patchy::kLayerMetadataTextParagraphRuns] = "v1\n0\t4\tcenter\n4\t6\tcenter";
    }
    scene.rerender();
    if (test.from_file) {
      scene.save_and_reopen("edit");
    }
    const auto before = scene.ink();
    if (scene.open() == nullptr) {
      return;
    }
    const auto session = scene.preview().value_or(Placed{});
    CHECK(session.first_letter == before.first_letter);
    const bool turned = test.transform != nullptr;
    for (const double shift : {70.0, -30.0, -120.0}) {
      scene.shift_letters(1, 3, shift);
      const auto shown = scene.preview().value_or(Placed{});
      if (shown.first_letter != before.first_letter) {
        std::cout << "  " << test.name << " shifted " << shift << ": " << text_of(shown) << ", before " << text_of(before)
                  << '\n';
      }
      CHECK(shown.first_letter == before.first_letter);
      if (shift == 70.0) {
        // Right of the column, which a quarter turn clockwise makes below it.
        CHECK(turned ? shown.ink.bottom() > before.ink.bottom() + 30 : shown.ink.right() > before.ink.right() + 30);
      }
    }
    scene.shift_letters(1, 3, 0.0);
    check_same(scene.preview().value_or(Placed{}), session, std::string(test.name) + " back in the column");
    scene.shift_letters(1, 3, 70.0);
    const auto shown = scene.preview().value_or(Placed{});
    scene.commit();
    check_same(scene.ink(), shown, std::string(test.name) + " applied");
    if (scene.open() == nullptr) {
      return;
    }
    check_same(scene.preview().value_or(Placed{}), shown, std::string(test.name) + " edited again");
    scene.commit();
    check_same(scene.ink(), shown, std::string(test.name) + " applied again");
  }
}

// Letters left of the first pixel column of the text: Free Transform and Move carry the whole layer.
void ui_vertical_baseline_shift_transforms_and_moves_with_the_layer() {
  const Story story{QStringLiteral("Dug"), {{0, 1, 60, 0.0}, {1, 1, 60, -140.0}, {2, 1, 60, 90.0}}};
  {
    Scene scene(Flow::Point, story);
    const auto before = scene.ink();
    CHECK(run_script(scene.window, QStringLiteral("const layer = app.activeDocument.activeLayer;"
                                                  "layer.x -= 20; layer.y += 35;")));
    scene.settle();
    const Placed moved{before.ink.translated(-20, 35), before.first_letter.translated(-20, 35)};
    check_same(scene.ink(), moved, "moved");
    if (scene.open() == nullptr) {
      return;
    }
    check_same(scene.preview().value_or(Placed{}), moved, "moved session");
    scene.commit();
    check_same(scene.ink(), moved, "moved and applied");
    CHECK(scene.saved_anchor() == QPointF(280.0, 125.0));
  }
  {
    Scene scene(Flow::Point, story);
    const auto before = scene.ink();
    require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
    CHECK(scene.canvas->begin_free_transform());
    CHECK(scene.canvas->rotate_free_transform_session(90.0));
    scene.canvas->finish_free_transform();
    scene.settle();
    const auto turned = scene.ink();
    std::cout << "  turned " << text_of(before) << " -> " << text_of(turned) << '\n';
    // About the middle of the ink: its size swaps, and the letters keep their places in it.
    CHECK(std::abs(turned.ink.width() - before.ink.height()) <= 2 && std::abs(turned.ink.height() - before.ink.width()) <= 2);
    CHECK(std::abs((turned.first_letter.top() - turned.ink.top()) - (before.first_letter.left() - before.ink.left())) <= 2);
    const auto middle_moves = QRectF(turned.ink).center() - QRectF(before.ink).center();
    CHECK(std::abs(middle_moves.x()) <= 9.0 && std::abs(middle_moves.y()) <= 9.0);
    if (scene.open() == nullptr) {
      return;
    }
    check_same(scene.preview().value_or(Placed{}), turned, "turned session");
    scene.commit();
    check_same(scene.ink(), turned, "turned and applied");
  }
  {
    // Twice the size: the font grows, the shifts with it, and the column stands at twice its distance.
    Scene scene(Flow::Point, story);
    const auto before = scene.ink();
    CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.resizeImage(1240, 1240);")));
    scene.settle();
    const auto larger = scene.ink();
    std::cout << "  doubled " << text_of(before) << " -> " << text_of(larger) << '\n';
    CHECK(std::abs(larger.first_letter.left() - 2 * before.first_letter.left()) <= 3);
    CHECK(std::abs(larger.ink.left() - 2 * before.ink.left()) <= 3 && std::abs(larger.ink.right() - 2 * before.ink.right()) <= 4);
    if (scene.open() == nullptr) {
      return;
    }
    const auto shown = scene.preview().value_or(Placed{});
    CHECK(std::abs(shown.first_letter.left() - larger.first_letter.left()) <= 1 && shown.ink.size() == larger.ink.size());
    scene.commit();
    const auto anchor = scene.saved_anchor();
    CHECK(std::abs(anchor.x() - 600.0) <= 1.5 && std::abs(anchor.y() - 180.0) <= 1.5);
  }
}

// Rasterize draws a layer that has no raster of its own from its settings; the PDF and SVG export
// draw the same plan through a painter.
void ui_vertical_baseline_shift_rasterizes_and_exports_in_place() {
  for (const auto flow : {Flow::Point, Flow::Box}) {
    Scene scene(flow, shifted_story());
    const auto drawn = scene.ink();
    QImage page(620, 620, QImage::Format_RGBA8888);
    page.fill(Qt::transparent);
    {
      QPainter painter(&page);
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setRenderHint(QPainter::TextAntialiasing);
      std::string note;
      CHECK(patchy::ui::draw_text_layer_to_painter(scene.layer(), painter, false, &note));
    }
    std::cout << "  " << name_of(flow) << " painter ink " << text_of(ink_rect(page, is_ink)) << ", layer "
              << text_of(drawn.ink) << '\n';
    CHECK(ink_rect(page, is_ink) == drawn.ink);

    const auto flat = patchy::Compositor{}.flatten_rgb8(std::as_const(scene.document()));
    if (flow == Flow::Box) {
      auto* layer = scene.document().find_layer(scene.id);
      layer->set_pixels(patchy::PixelBuffer());
      layer->set_bounds(patchy::Rect{120, 60, kBoxWidth, kBoxHeight});
    }
    scene.document().set_active_layer(scene.id);
    require_action(scene.window, "layerRasterizeAction")->trigger();
    scene.settle();
    const auto* raster = layer_named(std::as_const(scene.document()), "Title");
    CHECK(raster != nullptr && !patchy::layer_is_text(*raster));
    if (raster != nullptr) {
      CHECK(!raster->metadata().contains(patchy::kLayerMetadataTextVerticalAnchor));
      check_same(Scene::placed(raster->pixels(), raster->bounds()), drawn, name_of(flow) + " rasterized");
    }
    const auto after = patchy::Compositor{}.flatten_rgb8(std::as_const(scene.document()));
    CHECK(std::equal(flat.data().begin(), flat.data().end(), after.data().begin(), after.data().end()));
  }
}

// ---- The session on the canvas ----

struct EditingScene : Scene {
  QTransform to_document;

  EditingScene(Flow text_flow, bool turned) : Scene(text_flow, shifted_story()) {
    if (turned) {
      auto& metadata = document().find_layer(id)->metadata();
      metadata[patchy::kLayerMetadataTextTransform] = "0 1 -1 0 480 120";
      metadata[patchy::kLayerMetadataTextSize] = "60";  // the margin of plan_of's layout
      rerender();
      const auto placed = patchy::parse_layer_affine_transform(layer().metadata().at(patchy::kLayerMetadataTextTransform));
      CHECK(placed.has_value() && std::abs((*placed)[1] - 1.0) < 0.001);
      if (placed.has_value()) {
        to_document = QTransform((*placed)[0], (*placed)[1], (*placed)[2], (*placed)[3], (*placed)[4], (*placed)[5]);
      }
    } else if (flow == Flow::Box) {
      to_document = QTransform::fromTranslate(120.0, 60.0);
    } else {
      const auto anchor = plan_of(story, flow).vertical_plan.anchor;
      to_document = QTransform::fromTranslate(std::round(300.0 - anchor.x()), std::round(90.0 - anchor.y()));
    }
  }

  [[nodiscard]] QRectF letter(int position, int length = 1) const {
    return QRectF(drawn_letters(story, flow, position, length));
  }
  [[nodiscard]] QPoint on_canvas(QPointF local) const {
    return canvas->widget_position_for_document_point(to_document.map(local).toPoint());
  }
  [[nodiscard]] QImage shown() {
    process_events_for(60);
    return page();
  }
};

// Share of the pixels of `local` that differ between two pictures of the canvas.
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

void editing_scene_follows_letters(Flow flow, bool turned) {
  EditingScene scene(flow, turned);
  const auto name = name_of(flow) + (turned ? " turned" : " upright");
  const auto layer_count = std::as_const(scene.document()).layers().size();
  const auto drawn = scene.ink();
  // The click that opens the session, on a letter beside its column.
  require_action(scene.window, "toolTypeAction")->trigger();
  click_widget_like_a_user(*scene.canvas, scene.on_canvas(scene.letter(2).center()));
  process_events_for(200);
  scene.settle();
  auto* editor = scene.editor();
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    std::cout << "  " << name << ": a click on a shifted letter opened no session\n";
    return;
  }
  CHECK(editor->toPlainText() == scene.story.text);
  CHECK(editor->textCursor().position() == 2 || editor->textCursor().position() == 3);
  CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool() == turned);

  // The highlight covers the letters where they are, and leaves the places they left alone.
  auto cursor = editor->textCursor();
  cursor.setPosition(0);
  editor->setTextCursor(cursor);
  const auto bare = scene.shown();
  editor->selectAll();
  const auto selected = scene.shown();
  save_widget_artifact("vertical_baseline_shift_highlight_" + name_of(flow) + (turned ? "_turned" : "_upright"),
                       *scene.canvas);
  for (const auto& [start, length] : std::vector<std::pair<int, int>>{{0, 1}, {1, 2}, {4, 1}, {5, 2}, {8, 2}}) {
    const auto share = changed_share(scene, bare, selected, scene.letter(start, length));
    std::cout << "  " << name << " characters " << start << "+" << length << ": " << static_cast<int>(share * 100.0)
              << "% highlighted\n";
    CHECK(share > 0.9);  // the tail of a g hangs below its cell
  }
  // Where "g" would stand in its column, right of the "S" raised toward it.
  const QRectF left_behind =
      QRectF(drawn_letters(level_story(scene.story), flow, 2)).adjusted(8.0, 4.0, -8.0, -8.0);
  CHECK(changed_share(scene, bare, selected, left_behind) < 0.05);

  // A click on each letter keeps the session and hits that letter.
  for (const int position : {1, 5, 0, 2, 4, 6, 9, 1}) {
    auto target = scene.letter(position).center();
    if (turned && (position == 5 || position == 6)) {
      target.rx() -= 10.0;  // clear of the band along the frame that resizes the box
    }
    click_widget_like_a_user(*scene.canvas, scene.on_canvas(target));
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
  }

  // A double click on a raised letter selects its word.
  const auto twice = scene.on_canvas(scene.letter(1).center());
  if (auto* target = scene.canvas->childAt(twice); target != nullptr) {
    process_events_for(QApplication::doubleClickInterval() + 50);
    send_double_click(*target, target->mapFrom(scene.canvas, twice));
    CHECK(scene.editor() == editor);
    CHECK(editor->textCursor().selectionStart() == 0 && editor->textCursor().selectionEnd() == 3);
  } else {
    CHECK(!"nothing takes a click on a shifted letter");
  }

  // The caret between two raised letters is drawn there, and the input method is told the same place.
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
  const auto plan = plan_of(scene.story, flow);
  const auto caret = geometry_of(plan).caret_rect(2);
  int columns = 0;
  for (double x = caret.left() + 2.0; x < caret.right() - 2.0; x += 1.0) {
    columns += changed_share(scene, elsewhere, standing, QRectF(x, caret.top() - 2.0, 1.0, 6.0)) > 0.0 ? 1 : 0;
  }
  std::cout << "  " << name << " caret shows on " << columns << " of " << static_cast<int>(caret.width()) - 4
            << " columns under the raised letter\n";
  CHECK(columns >= static_cast<int>(caret.width()) - 6);
  const auto spoken = editor->inputMethodQuery(Qt::ImCursorRectangle).toRect();
  // From the caret on along the column, so candidates stay off the letters still to come.
  const QRect told(editor->viewport()->mapTo(scene.canvas, spoken.topLeft()), spoken.size());
  const auto expected = scene.on_canvas(caret.center());
  std::cout << "  " << name << " input method at " << text_of(told) << ", caret at " << expected.x() << ','
            << expected.y() << '\n';
  CHECK(told.adjusted(-4, -4, 4, 4).contains(expected));
  CHECK(std::min(told.width(), told.height()) < 80);
  QApplication::setCursorFlashTime(flash);

  scene.commit();
  check_same(scene.ink(), drawn, name + " applied");
  CHECK(std::as_const(scene.document()).layers().size() == layer_count);
  CHECK(scene.canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay")) == nullptr);
}

void ui_vertical_baseline_shift_point_session_follows_the_letters() {
  editing_scene_follows_letters(Flow::Point, false);
}

void ui_vertical_baseline_shift_box_session_follows_the_letters() {
  editing_scene_follows_letters(Flow::Box, false);
}

void ui_vertical_baseline_shift_turned_session_follows_the_letters() {
  editing_scene_follows_letters(Flow::Point, true);
}

// A shift chosen for the next letter puts the caret where that letter will be.
void ui_vertical_baseline_shift_caret_waits_beside_the_column() {
  Scene scene(Flow::Point, level_story(shifted_story()));
  auto* editor = scene.open();
  if (editor == nullptr) {
    return;
  }
  auto cursor = editor->textCursor();
  cursor.setPosition(2);
  editor->setTextCursor(cursor);
  scene.settle();
  const auto caret = [&] { return editor->property("patchy.previewCaretRect").toRect(); };
  const auto in_column = caret();
  auto format = editor->currentCharFormat();
  format.setProperty(patchy::ui::kTextBaselineShiftFormatProperty, 40.0);
  editor->setCurrentCharFormat(format);
  process_events_for(60);
  scene.settle();
  editor->viewport()->update();
  process_events_for(60);
  const auto waiting = caret();
  editor->insertPlainText(QStringLiteral("n"));
  (void)scene.preview();
  const auto after = caret();
  std::cout << "  caret in the column " << text_of(in_column) << ", waiting " << text_of(waiting) << ", after the letter "
            << text_of(after) << '\n';
  CHECK(std::abs(waiting.left() - in_column.left() - 40) <= 1 && waiting.top() == in_column.top());
  CHECK(std::abs(after.left() - waiting.left()) <= 1 && std::abs(after.top() - waiting.top() - 60) <= 1);
  scene.commit();
}

}  // namespace

std::vector<patchy::test::TestCase> text_vertical_baseline_shift_tests() {
  return {
      {"ui_vertical_baseline_shift_moves_letters_sideways", ui_vertical_baseline_shift_moves_letters_sideways},
      {"ui_vertical_baseline_shift_keeps_the_columns_in_place", ui_vertical_baseline_shift_keeps_the_columns_in_place},
      {"ui_vertical_text_without_baseline_shift_is_unchanged", ui_vertical_text_without_baseline_shift_is_unchanged},
      {"ui_vertical_scripts_stand_where_photoshop_draws_them", ui_vertical_scripts_stand_where_photoshop_draws_them},
      {"ui_vertical_baseline_shift_highlight_and_caret_follow_letters",
       ui_vertical_baseline_shift_highlight_and_caret_follow_letters},
      {"ui_vertical_baseline_shift_clicks_hit_the_letters", ui_vertical_baseline_shift_clicks_hit_the_letters},
      {"ui_vertical_text_without_baseline_shift_edits_as_before",
       ui_vertical_text_without_baseline_shift_edits_as_before},
      {"ui_vertical_baseline_shift_session_commit_undo_and_psd", ui_vertical_baseline_shift_session_commit_undo_and_psd},
      {"ui_vertical_baseline_shift_old_file_keeps_its_column", ui_vertical_baseline_shift_old_file_keeps_its_column},
      {"ui_vertical_baseline_shift_box_from_a_file_stays_in_place",
       ui_vertical_baseline_shift_box_from_a_file_stays_in_place},
      {"ui_vertical_baseline_shift_edits_leave_the_column", ui_vertical_baseline_shift_edits_leave_the_column},
      {"ui_vertical_baseline_shift_transforms_and_moves_with_the_layer",
       ui_vertical_baseline_shift_transforms_and_moves_with_the_layer},
      {"ui_vertical_baseline_shift_rasterizes_and_exports_in_place",
       ui_vertical_baseline_shift_rasterizes_and_exports_in_place},
      {"ui_vertical_baseline_shift_point_session_follows_the_letters",
       ui_vertical_baseline_shift_point_session_follows_the_letters},
      {"ui_vertical_baseline_shift_box_session_follows_the_letters",
       ui_vertical_baseline_shift_box_session_follows_the_letters},
      {"ui_vertical_baseline_shift_turned_session_follows_the_letters",
       ui_vertical_baseline_shift_turned_session_follows_the_letters},
      {"ui_vertical_baseline_shift_caret_waits_beside_the_column",
       ui_vertical_baseline_shift_caret_waits_beside_the_column},
  };
}
