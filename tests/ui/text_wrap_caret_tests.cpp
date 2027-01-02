// The text cursor where a line wraps by itself (docs/text-tool-layout.md, "Where a line wraps"): the
// end of one line and the start of the next are one place in the text, and two on the page. Clicks,
// Home, End, Up, Down and selections say which of the two is meant, in every kind of text.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_area.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/text_area_layout.hpp"
#include "ui/text_document.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFontDatabase>
#include <QImage>
#include <QScopeGuard>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdio>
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

const auto kWords = QStringLiteral("Several short words that go on and on over a few lines");
// Wraps after its hyphens, without a space.
const auto kHyphens = QStringLiteral("well-known-and-much-loved-hyphenated-words-over-lines");
const auto kJapanese = QString::fromUtf8(
    "\xe6\x9d\xb1\xe4\xba\xac\xe9\x83\xbd\xe5\xa4\xa7\xe9\x98\xaa\xe5\xba\x9c\xe4\xba\xac\xe9\x83\xbd\xe5\xba\x9c"
    "\xe5\x8c\x97\xe6\xb5\xb7\xe9\x81\x93\xe7\xa5\x9e\xe5\xa5\x88\xe5\xb7\x9d\xe7\x9c\x8c");
const auto kHebrew = QString::fromUtf8(
    "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d \xd7\x98\xd7\x95\xd7\x91 \xd7\x9e\xd7\x90\xd7\x95\xd7\x93 "
    "\xd7\x95\xd7\x92\xd7\x9d \xd7\xa2\xd7\x95\xd7\x93 \xd7\x9e\xd7\x9c\xd7\x99\xd7\x9d \xd7\x9b\xd7\x90\xd7\x9f");

void register_families() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file :
         {"carlito/Carlito-Regular.ttf", "liberation/LiberationSans-Regular.ttf", "noto_sans_jp/NotoSansJP-Regular.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
}

// Collects what is wrong, so one run names every case.
struct Findings {
  std::vector<std::string> wrong;

  void expect(bool held, const std::string& what) {
    if (!held) {
      wrong.push_back(what);
    }
  }
  void finish() const {
    for (const auto& line : wrong) {
      std::printf("  %s\n", line.c_str());
    }
    std::fflush(stdout);
    CHECK(wrong.empty());
  }
};

// A line as it is drawn, in the text's own pixels.
struct DrawnLine {
  int start{0};
  int end{0};
  bool wraps{false};        // its end is the start of the next one
  bool after_space{false};  // it wraps after a space
  double top{0.0};
  double height{0.0};
  double start_x{0.0};
  double end_x{0.0};    // after its last letter
  double shown_end{0};  // after its last letter that is not the space it wraps at

  [[nodiscard]] double middle() const { return top + height / 2.0; }
  [[nodiscard]] bool right_to_left() const { return shown_end < start_x; }
  // Where End puts the cursor: in front of a space the line wraps at.
  [[nodiscard]] int last_place() const { return end - (wraps && after_space ? 1 : 0); }
};

struct Case {
  const char* name;
  QString text;
  QString options;
  const char* font{"Carlito"};
  QTransform transform{};
  const char* paragraphs{nullptr};
  bool photoshop{false};
};

// One text layer in a document at 100%, open in a text session.
struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};

  explicit Scene(const Case& given) {
    register_families();
    show_window(window);
    window.resize(1200, 860);
    CHECK(run_script(window, QStringLiteral("const d = app.newDocument(720, 480, {name: 'Wrap'});\n"
                                            "d.addTextLayer('%1', {font: '%2', size: 40, color: '#1040c0'%3}).name ="
                                            " 'Title';")
                                 .arg(given.text, QLatin1String(given.font), given.options)));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    auto* title = document().find_layer(layer().id());
    if (given.paragraphs != nullptr) {
      title->metadata()[patchy::kLayerMetadataTextParagraphRuns] =
          QString::fromLatin1(given.paragraphs).arg(given.text.size()).toStdString();
    }
    if (given.photoshop) {
      title->metadata()[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
    }
    if (!given.transform.isIdentity()) {
      const auto& to = given.transform;
      title->metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(
          patchy::LayerAffineTransform{to.m11(), to.m12(), to.m21(), to.m22(), to.dx(), to.dy()});
    }
    document().set_active_layer(title->id());
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
    MainWindowTestAccess::mark_active_session_saved(window);
    require_action(window, "toolTypeAction")->trigger();
    settle();
    MainWindowTestAccess::edit_text_layer(window, layer().id());
    settle();
    CHECK(editor() != nullptr);
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer() {
    const auto* found = layer_named(std::as_const(document()), "Title");
    CHECK(found != nullptr);
    return *found;
  }
  [[nodiscard]] QTextEdit* editor() const { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); }
  [[nodiscard]] QWidget* overlay() const {
    return editor()->property("patchy.transformedPreviewOverlayActive").toBool()
               ? canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"))
               : nullptr;
  }

  void settle() {
    QApplication::processEvents();
    if (editor() != nullptr) {
      (void)wait_for_text_editor_settled(*canvas, 3000);
    }
    CHECK(process_events_until([this] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  }

  // The drawn lines, from the layout the session draws with.
  [[nodiscard]] std::vector<DrawnLine> lines() const {
    const auto* layout = editor()->findChild<QTextDocument*>(QStringLiteral("patchy.caretLayoutDocument"));
    CHECK(layout != nullptr);
    std::vector<DrawnLine> out;
    if (layout == nullptr) {
      return out;
    }
    std::vector<patchy::ui::BoxTextLineRenderItem> items;
    if (const auto area = patchy::text_area_for_layer(const_cast<Scene*>(this)->layer()); area.has_value()) {
      items = patchy::ui::area_text_layout_plan(*layout, *area).lines;
    } else if (editor()->property("patchy.textLayoutMode").toString() ==
               QLatin1String(patchy::kTextLayoutModePhotoshop)) {
      items = patchy::ui::photoshop_text_layout_plan(*layout, true).lines;
    } else {
      for (auto block = layout->begin(); block.isValid(); block = block.next()) {
        for (int index = 0; index < block.layout()->lineCount(); ++index) {
          items.push_back({block.layout()->lineAt(index),
                           layout->documentLayout()->blockBoundingRect(block).topLeft(), QRectF(), block.position()});
        }
      }
    }
    for (std::size_t index = 0; index < items.size(); ++index) {
      const auto& item = items[index];
      const auto text = layout->findBlock(item.block_position).text();
      const int first = item.line.textStart();
      const int past = first + item.line.textLength();
      DrawnLine line;
      line.start = item.block_position + first;
      line.end = item.block_position + past;
      line.wraps = index + 1U < items.size() && items[index + 1U].block_position == item.block_position;
      line.after_space = past > first && text.at(past - 1).isSpace();
      line.top = item.block_origin.y() + item.line.y();
      line.height = item.line.ascent() + item.line.descent();
      line.start_x = item.block_origin.x() + item.line.cursorToX(first);
      line.end_x = item.block_origin.x() + item.line.cursorToX(past);
      line.shown_end =
          item.block_origin.x() + item.line.cursorToX(line.wraps && line.after_space ? past - 1 : past);
      out.push_back(line);
    }
    return out;
  }

  // The caret as drawn, in the text's own pixels: the middle of its bar.
  [[nodiscard]] QPointF caret() const {
    if (auto* above = overlay(); above != nullptr) {
      above->repaint();  // publishes the polygon for this cursor
      QPolygonF polygon;
      for (const auto& point : above->property("patchy.transformedTextCaretPolygon").toList()) {
        polygon << point.toPointF();
      }
      QPointF middle;
      for (const auto& corner : polygon) {
        middle += corner / std::max<qsizetype>(1, polygon.size());
      }
      const auto origin = QPointF(canvas->widget_position_for_document_point(QPoint(0, 0)));
      return to_page().inverted().map(middle - origin);
    }
    return QRectF(editor()->property("patchy.previewCaretRect").toRect()).center();
  }
  [[nodiscard]] QTransform to_page() const {
    const auto stored = patchy::parse_layer_affine_transform(
        const_cast<Scene*>(this)->layer().metadata().at(patchy::kLayerMetadataTextTransform));
    CHECK(stored.has_value());
    return stored.has_value() ? QTransform((*stored)[0], (*stored)[1], (*stored)[2], (*stored)[3], (*stored)[4], (*stored)[5])
                              : QTransform();
  }
  [[nodiscard]] QPoint on_canvas(QPointF local) const {
    if (overlay() != nullptr) {
      return (to_page().map(local) + QPointF(canvas->widget_position_for_document_point(QPoint(0, 0)))).toPoint();
    }
    return editor()->viewport()->mapTo(canvas, local.toPoint());
  }

  void click(QPointF local) {
    // Never the second click of a double click.
    QTest::qWait(0);
    click_widget_like_a_user(*canvas, on_canvas(local));
    QApplication::processEvents();
  }
  void press(int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QTest::keyClick(editor(), static_cast<Qt::Key>(key), modifiers);
    QApplication::processEvents();
  }
  void place(int position) {
    auto cursor = editor()->textCursor();
    cursor.setPosition(position);
    editor()->setTextCursor(cursor);
    QApplication::processEvents();
  }
  [[nodiscard]] int position() const { return editor()->textCursor().position(); }
};

std::string text_of(QPointF point) {
  return std::to_string(static_cast<int>(std::lround(point.x()))) + "," +
         std::to_string(static_cast<int>(std::lround(point.y())));
}

// The cursor stands at `x` on `line`, at `position` in the text.
void expect_caret(Findings& findings, const Scene& scene, const DrawnLine& line, int position, double x,
                  const std::string& what) {
  const auto caret = scene.caret();
  const bool there = std::abs(caret.x() - x) <= 4.0 && std::abs(caret.y() - line.middle()) <= 4.0;
  findings.expect(scene.position() == position && there,
                  what + ": at " + std::to_string(scene.position()) + ", drawn at " + text_of(caret) + ", not at " +
                      std::to_string(position) + ", " + text_of(QPointF(x, line.middle())));
}

std::vector<Case> cases() {
  return {
      {"words", kWords, QStringLiteral(", x: 60, y: 40, box: {width: 330, height: 400}")},
      {"Photoshop layout", kWords, QStringLiteral(", x: 60, y: 40, box: {width: 330, height: 400}"), "Carlito", {},
       nullptr, true},
      {"hyphens", kHyphens, QStringLiteral(", x: 60, y: 40, box: {width: 260, height: 400}")},
      {"Japanese", kJapanese, QStringLiteral(", x: 60, y: 40, box: {width: 185, height: 400}"), "Noto Sans JP"},
      {"list", kWords, QStringLiteral(", x: 60, y: 40, box: {width: 330, height: 400}"), "Carlito", {},
       "v6\n0\t%1\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\tlist:number:0"},
      {"right to left", kHebrew, QStringLiteral(", x: 60, y: 40, box: {width: 330, height: 400}"), "Liberation Sans"},
      {"slanted words", kWords, QStringLiteral(", x: 60, y: 40, box: {width: 330, height: 400}"), "Carlito",
       QTransform(1.0, 0.0, -0.2, 1.0, 150.0, 40.0)},
      {"slanted hyphens", kHyphens, QStringLiteral(", x: 60, y: 40, box: {width: 260, height: 400}"), "Carlito",
       QTransform(1.0, 0.0, -0.2, 1.0, 150.0, 40.0)},
      {"area", kWords + QLatin1Char(' ') + kWords,
       QStringLiteral(", area: {subpaths: [{closed: true, anchors: [{x: 40, y: 30}, {x: 600, y: 30}, {x: 600, y: 440},"
                      " {x: 380, y: 440}, {x: 380, y: 110}, {x: 260, y: 110}, {x: 260, y: 440}, {x: 40, y: 440}]}]}")},
  };
}

// The plan of one layout: `runs` gives every second word of it a baseline shift.
struct Layout {
  const char* name;
  QString text;
  const char* font;
  int width;
  int height;
  bool photoshop{false};
  bool vertical{false};
  bool area{false};
  bool shifted{false};
};

patchy::ui::TextRenderPlan plan_of(const Layout& layout) {
  patchy::ui::TextToolSettings settings;
  settings.text = layout.text;
  settings.family = QLatin1String(layout.font);
  settings.size = 40;
  settings.boxed = true;
  settings.box_width = layout.width;
  settings.box_height = layout.height;
  settings.photoshop_layout = layout.photoshop;
  settings.vertical = layout.vertical;
  if (layout.area) {
    // A notch cuts the middle out, across the lines: each row below it, or column beside it, has two spans.
    const double w = layout.width;
    const double h = layout.height;
    patchy::VectorPath path;
    auto& outline = path.subpaths.emplace_back();
    outline.closed = true;
    const auto corners =
        layout.vertical
            ? std::vector<QPointF>{{0, 0}, {w, 0}, {w, h}, {0, h}, {0, h * 0.6}, {w * 0.7, h * 0.6}, {w * 0.7, h * 0.4}, {0, h * 0.4}}
            : std::vector<QPointF>{{0, 0}, {w, 0}, {w, h}, {w * 0.6, h}, {w * 0.6, 80}, {w * 0.4, 80}, {w * 0.4, h}, {0, h}};
    for (const auto& corner : corners) {
      outline.anchors.push_back({corner.x(), corner.y(), corner.x(), corner.y(), corner.x(), corner.y(), false});
    }
    settings.area = path;
  }
  QString runs;
  if (layout.shifted) {
    runs = QStringLiteral("v8");
    for (int start = 0; start < layout.text.size(); start += 5) {
      runs += QStringLiteral("\n%1\t%2\t40\t0\t0\t#000000\t%3\tauto\t0\t1\t1\t0\t\t0\t0\t%4")
                  .arg(start)
                  .arg(std::min<qsizetype>(5, layout.text.size() - start))
                  .arg(QString::fromLatin1(QString::fromLatin1(layout.font).toUtf8().toPercentEncoding()))
                  .arg(start % 10 == 0 ? 0 : 14);
    }
  }
  return patchy::ui::build_text_render_plan(settings, Qt::black, layout.width, QString(), runs, std::nullopt, 1.0,
                                            QTransform(), 1.0);
}

patchy::ui::TextLineGeometry geometry_of(const Layout& layout, const patchy::ui::TextRenderPlan& plan) {
  using patchy::ui::TextLineGeometry;
  if (layout.vertical) {
    return TextLineGeometry::from_vertical_plan(*plan.built.document, plan.vertical_plan);
  }
  return layout.area ? TextLineGeometry::from_lines(*plan.built.document, plan.line_render_items)
                     : TextLineGeometry::build(*plan.built.document, true, layout.photoshop);
}

// Each of the two places has its own caret, a click on it comes back to it, and the line around it is its own.
void ui_text_wrap_caret_places_in_every_layout() {
  using patchy::ui::TextPlace;
  register_families();
  Findings findings;
  const auto breaks = QStringLiteral("One two three\nfour five six seven eight") + QChar(QChar::LineSeparator) +
                      QStringLiteral("nine ten");
  for (const auto& layout : std::vector<Layout>{
           {"words", kWords, "Carlito", 330, 400},
           {"words, Photoshop layout", kWords, "Carlito", 330, 400, true},
           {"hyphens", kHyphens, "Carlito", 260, 400},
           {"hyphens, Photoshop layout", kHyphens, "Carlito", 260, 400, true},
           {"Japanese", kJapanese, "Noto Sans JP", 185, 400},
           {"right to left", kHebrew, "Liberation Sans", 260, 400},
           {"line breaks", breaks, "Carlito", 250, 400},
           {"shifted words", kWords, "Carlito", 330, 400, false, false, false, true},
           {"shifted hyphens", kHyphens, "Carlito", 260, 400, false, false, false, true},
           {"area", kWords + QLatin1Char(' ') + kWords, "Carlito", 560, 420, false, false, true},
           {"vertical words", kWords, "Carlito", 400, 260, false, true},
           {"vertical hyphens", kHyphens, "Carlito", 400, 260, false, true},
           {"vertical Japanese", kJapanese, "Noto Sans JP", 400, 170, false, true},
           {"vertical line breaks", breaks, "Carlito", 400, 260, false, true},
           {"vertical shifted words", kWords, "Carlito", 400, 260, false, true, false, true},
           {"vertical area", kJapanese + kJapanese, "Noto Sans JP", 400, 400, false, true, true},
       }) {
    const auto plan = plan_of(layout);
    const auto geometry = geometry_of(layout, plan);
    const auto& document = *plan.built.document;
    // [start, end) of every line, or column, with its paragraph.
    struct Range {
      int start;
      int end;
      int block;
    };
    std::vector<Range> lines;
    if (layout.vertical) {
      for (const auto& column : plan.vertical_plan.columns) {
        lines.push_back({column.start, column.end, column.block_position});
      }
    } else {
      for (const auto& item : plan.line_render_items) {
        const auto start = item.block_position + item.line.textStart();
        lines.push_back({start, start + item.line.textLength(), item.block_position});
      }
    }
    int wraps = 0;
    int wrong_places = 0;
    for (std::size_t index = 0; index < lines.size(); ++index) {
      const auto [start, end, block] = lines[index];
      const auto what = std::string(layout.name) + ", line " + std::to_string(index + 1U) + ": ";
      const auto last_letter = end > start ? document.characterAt(end - 1) : QChar();
      const bool same_block = index + 1U < lines.size() && lines[index + 1U].block == block;
      const bool line_wraps = same_block && last_letter != QChar::LineSeparator;
      // Every place inside the line is one place.
      for (int position = start; position < end; ++position) {
        const bool also_an_end = position == start && index > 0U && lines[index - 1U].end == start;
        if (!also_an_end && geometry.caret_rect(position) != geometry.caret_rect(position, true)) {
          ++wrong_places;
        }
        if (geometry.line_range_at(position) != std::optional(std::make_pair(start, end))) {
          ++wrong_places;
        }
      }
      const auto start_caret = geometry.caret_rect(start);
      // A click on either half of a letter goes to that side of it.
      for (int position = start; position + 1 < end && !layout.vertical && !layout.shifted; ++position) {
        const auto before = geometry.caret_rect(position).center();
        const auto step = (geometry.caret_rect(position + 1).center() - before) / 4.0;
        const auto near_side = geometry.position_at(before + step);
        const auto far_side = geometry.position_at(before + 3.0 * step);
        findings.expect(std::abs(step.x()) < 1.0 || (near_side == position && far_side == position + 1),
                        what + "clicks on the letter at " + std::to_string(position) + " go to " +
                            std::to_string(near_side) + " and " + std::to_string(far_side));
      }
      const auto start_hit = geometry.place_at(start_caret.center());
      findings.expect(start_hit == TextPlace{start, false} || end == start,
                      what + "a click on the cursor at its start " + std::to_string(start) + " goes to " +
                          std::to_string(start_hit.position) + (start_hit.line_end ? ", end of a line" : ""));
      if (!line_wraps) {
        findings.expect(geometry.caret_rect(end) == geometry.caret_rect(end, true),
                        what + "its end is two places without a wrap");
        continue;
      }
      ++wraps;
      const auto end_caret = geometry.caret_rect(end, true);
      findings.expect(end_caret != geometry.caret_rect(end), what + "its end and the next start share one caret");
      findings.expect(geometry.line_range_at(end, true) == std::optional(std::make_pair(start, end)),
                      what + "the line around its end is another");
      const auto before = geometry.caret_rect(end - 1);
      findings.expect(layout.shifted || (layout.vertical ? std::abs(before.center().x() - end_caret.center().x()) < 0.01
                                                         : std::abs(before.top() - end_caret.top()) < 0.01),
                      what + "the cursor at its end is on another line");
      // Past the end: in front of a space it wraps after, else behind its last letter.
      const double along = layout.vertical                            ? 0.0
                           : end_caret.left() < geometry.caret_rect(start).left() ? -6.0
                                                                                  : 6.0;
      const auto past = end_caret.center() + QPointF(along, layout.vertical ? 6.0 : 0.0);
      const auto hit = geometry.place_at(past);
      const auto wanted = last_letter.isSpace() ? TextPlace{end - 1, false} : TextPlace{end, true};
      findings.expect(hit == wanted, what + "a click past its end goes to " + std::to_string(hit.position) +
                                         (hit.line_end ? ", end of a line" : "") + ", not " +
                                         std::to_string(wanted.position));
    }
    findings.expect(wraps >= (layout.text == breaks ? 1 : 2), std::string(layout.name) + ": " + std::to_string(wraps) + " lines wrap");
    findings.expect(wrong_places == 0,
                    std::string(layout.name) + ": " + std::to_string(wrong_places) + " places inside lines are off");
  }
  findings.finish();
}

// A click at the start of a wrapped line and Home there put the cursor at that start. A click past the
// end of the line above and End keep it on the line above.
void ui_text_wrap_caret_clicks_and_line_keys() {
  const auto flash = QApplication::cursorFlashTime();
  const auto restore = qScopeGuard([flash] { QApplication::setCursorFlashTime(flash); });
  QApplication::setCursorFlashTime(0);  // the cursor is in every picture
  Findings findings;
  for (const auto& given : cases()) {
    const auto name = QString::fromLatin1(given.name).replace(QLatin1Char(' '), QLatin1Char('_')).toStdString();
    Scene scene(given);
    if (scene.editor() == nullptr) {
      return;
    }
    const auto lines = scene.lines();
    const auto wraps = std::count_if(lines.begin(), lines.end(), [](const DrawnLine& line) { return line.wraps; });
    std::printf("  %s: %d lines, %d wrap\n", given.name, static_cast<int>(lines.size()), static_cast<int>(wraps));
    findings.expect(wraps >= 2, std::string(given.name) + ": too few lines wrap");
    for (std::size_t index = 0; index < lines.size(); ++index) {
      const auto& line = lines[index];
      const auto what = std::string(given.name) + ", line " + std::to_string(index + 1U) + ": ";
      const double inward = line.right_to_left() ? -1.0 : 1.0;
      const int middle = line.start + (line.end - line.start) / 2;
      const auto at_start = [&](const std::string& how) {
        expect_caret(findings, scene, line, line.start, line.start_x, what + how);
      };
      const auto at_end = [&](const std::string& how) {
        expect_caret(findings, scene, line, line.last_place(), line.shown_end, what + how);
      };
      // Clear of the box's own edge, which resizes it.
      scene.click(QPointF(line.start_x + 4.0 * inward, line.middle()));
      at_start("a click on the start");
      if (index == 1U) {
        save_widget_artifact("text_wrap_caret_" + name + "_start", *scene.canvas);
      }
      scene.place(middle);
      scene.press(Qt::Key_Home);
      at_start("Home");
      scene.press(Qt::Key_Home);
      at_start("Home twice");
      scene.click(QPointF(line.shown_end + 2.0 * inward, line.middle()));
      at_end("a click past the end");
      scene.press(Qt::Key_Home);
      at_start("Home after a click past the end");
      scene.place(middle);
      scene.press(Qt::Key_End);
      at_end("End");
      scene.press(Qt::Key_End);
      at_end("End twice");
      if (index == 0U) {
        save_widget_artifact("text_wrap_caret_" + name + "_end", *scene.canvas);
      }
      scene.press(Qt::Key_Home);
      at_start("Home after End");
      scene.place(middle);
      scene.press(Qt::Key_End, Qt::ShiftModifier);
      at_end("Shift+End");
      findings.expect(scene.editor()->textCursor().selectionStart() == middle, what + "Shift+End moved the other end");

      // Up and Down from both places, where the lines stand below each other.
      if (index == 0U || lines[index - 1U].top >= line.top || lines.back().top == lines[lines.size() - 2U].top) {
        continue;
      }
      const auto& above = lines[index - 1U];
      scene.place(above.start + (above.end - above.start) / 2);
      scene.press(Qt::Key_Home);
      scene.press(Qt::Key_Down);
      at_start("Down from the start of the line above");
      scene.press(Qt::Key_Up);
      expect_caret(findings, scene, above, above.start, above.start_x, what + "Up again");
      scene.press(Qt::Key_End);
      scene.press(Qt::Key_Down);
      const auto caret = scene.caret();
      findings.expect(std::abs(caret.y() - line.middle()) <= 4.0,
                      what + "Down from the end of the line above is at " + text_of(caret));
      scene.press(Qt::Key_Up);
      const auto back = scene.caret();
      findings.expect(std::abs(back.y() - above.middle()) <= 4.0 && std::abs(back.x() - above.shown_end) <= 4.0,
                      what + "Up again to the end is at " + text_of(back) + ", not " +
                          text_of(QPointF(above.shown_end, above.middle())));
    }
  }
  findings.finish();
}

// What is typed at the start of a wrapped line stays there, with the cursor after it.
void ui_text_wrap_caret_typing_goes_to_the_start() {
  Findings findings;
  for (const auto& given : cases()) {
    if (given.text != kWords) {
      continue;
    }
    Scene scene(given);
    if (scene.editor() == nullptr) {
      return;
    }
    const auto lines = scene.lines();
    const auto& second = lines[1];
    const auto text = scene.editor()->toPlainText();
    scene.click(QPointF(second.start_x + 4.0, second.middle()));
    scene.press(Qt::Key_I);
    scene.settle();
    const auto typed = scene.lines();
    const auto wanted = QString(text).insert(second.start, QLatin1Char('i'));
    findings.expect(scene.editor()->toPlainText() == wanted, std::string(given.name) + ": the letter is elsewhere");
    findings.expect(typed.size() > 1U && typed[1].start == second.start, std::string(given.name) + ": the lines moved");
    const auto caret = scene.caret();
    findings.expect(scene.position() == second.start + 1 && std::abs(caret.y() - second.middle()) <= 4.0 &&
                        caret.x() > second.start_x + 2.0 && caret.x() < second.start_x + 20.0,
                    std::string(given.name) + ": after typing the cursor is at " + text_of(caret));
  }
  findings.finish();
}

// A selection's cursor stands at its letters, and a triple click takes the line that was clicked.
void ui_text_wrap_caret_selections_keep_to_their_line() {
  Findings findings;
  for (const auto& given : cases()) {
    if (given.text != kHyphens) {
      continue;
    }
    Scene scene(given);
    if (scene.editor() == nullptr) {
      return;
    }
    const auto lines = scene.lines();
    const auto& first = lines[0];
    const auto& second = lines[1];
    const auto on_line = [&](const DrawnLine& line, double x, const std::string& what) {
      const auto caret = scene.caret();
      findings.expect(std::abs(caret.x() - x) <= 4.0 && std::abs(caret.y() - line.middle()) <= 4.0,
                      std::string(given.name) + ": " + what + " shows the cursor at " + text_of(caret));
    };
    auto cursor = scene.editor()->textCursor();
    cursor.setPosition(first.start + 2);
    cursor.setPosition(first.end, QTextCursor::KeepAnchor);
    scene.editor()->setTextCursor(cursor);
    QApplication::processEvents();
    on_line(first, first.end_x, "a selection to the end of the first line");
    cursor.setPosition(second.end);
    cursor.setPosition(second.start, QTextCursor::KeepAnchor);
    scene.editor()->setTextCursor(cursor);
    QApplication::processEvents();
    on_line(second, second.start_x, "a selection back to the start of the second line");

    // A step to the right and back comes from the later line; the end of the first is forgotten.
    scene.place(first.start + 2);
    scene.press(Qt::Key_End);
    on_line(first, first.end_x, "End");
    scene.press(Qt::Key_Right);
    scene.press(Qt::Key_Left);
    on_line(second, second.start_x, "a step to the right and back");

    const auto point = scene.on_canvas(QPointF(second.start_x + 4.0, second.middle()));
    auto* target = scene.canvas->childAt(point);
    CHECK(target != nullptr);
    if (target == nullptr) {
      return;
    }
    const auto local = target->mapFrom(scene.canvas, point);
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick,
                            QEvent::MouseButtonRelease, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
      send_mouse(*target, type, local, Qt::LeftButton,
                 type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton);
    }
    const auto taken = scene.editor()->textCursor();
    findings.expect(taken.selectionStart() == second.start && taken.selectionEnd() == second.end,
                    std::string(given.name) + ": a triple click on the second line takes " +
                        std::to_string(taken.selectionStart()) + " to " + std::to_string(taken.selectionEnd()));
    on_line(second, second.end_x, "a triple click");
  }
  findings.finish();
}

// A size chosen at the start of a wrapped line waits there, as tall as the next letter will be.
void ui_text_wrap_caret_waits_where_the_next_letter_goes() {
  Findings findings;
  for (const auto& given : cases()) {
    if (given.text != kWords || !given.transform.isIdentity()) {
      continue;
    }
    Scene scene(given);
    if (scene.editor() == nullptr) {
      return;
    }
    const auto second = scene.lines()[1];
    scene.click(QPointF(second.start_x + 4.0, second.middle()));
    auto format = scene.editor()->currentCharFormat();
    auto font = format.font();
    font.setPixelSize(56);
    format.setFont(font);
    format.setProperty(patchy::ui::kTextExactSizeFormatProperty, 56.0);
    scene.editor()->setCurrentCharFormat(format);
    scene.settle();
    scene.editor()->viewport()->repaint();
    const auto waiting = scene.editor()->property("patchy.previewCaretRect").toRect();
    scene.press(Qt::Key_I);
    scene.settle();
    const auto typed = scene.editor()->property("patchy.previewCaretRect").toRect();
    findings.expect(std::abs(waiting.left() - second.start_x) <= 2.0 && waiting.height() > second.height * 1.2 &&
                        std::abs(waiting.top() - typed.top()) <= 2 && std::abs(waiting.height() - typed.height()) <= 2,
                    std::string(given.name) + ": the cursor waits at " + text_of(waiting.center()) + ", " +
                        std::to_string(waiting.height()) + " px tall, and typing puts it at " + text_of(typed.center()) +
                        ", " + std::to_string(typed.height()) + " px tall");
  }
  findings.finish();
}

}  // namespace

std::vector<patchy::test::TestCase> text_wrap_caret_tests() {
  return {
      {"ui_text_wrap_caret_places_in_every_layout", ui_text_wrap_caret_places_in_every_layout},
      {"ui_text_wrap_caret_clicks_and_line_keys", ui_text_wrap_caret_clicks_and_line_keys},
      {"ui_text_wrap_caret_typing_goes_to_the_start", ui_text_wrap_caret_typing_goes_to_the_start},
      {"ui_text_wrap_caret_selections_keep_to_their_line", ui_text_wrap_caret_selections_keep_to_their_line},
      {"ui_text_wrap_caret_waits_where_the_next_letter_goes", ui_text_wrap_caret_waits_where_the_next_letter_goes},
  };
}
