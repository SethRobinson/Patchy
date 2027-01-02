// Bullets and numbering (GitHub issue 899, docs/text-lists.md): where markers and the lines beside
// them go in every kind of text, the keys and clicks of a text session, the Paragraph panel, scripts,
// and what a PSD, a PDF and Convert to Shape make of a list.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_lists.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/main_window.hpp"
#include "ui/text_document.hpp"
#include "ui/text_find_replace.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_list_markers.hpp"
#include "ui/text_path_layout.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QImage>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSpinBox>
#include <QStringList>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextLayout>
#include <QTimer>
#include <QTransform>
#if defined(PATCHY_HAVE_QT_PDF)
#include <QPdfDocument>
#include <QPdfSelection>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::TextList;
using patchy::TextListStyle;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

// Collects what is wrong, so one run names every case.
struct Findings {
  std::vector<std::string> wrong;

  void expect(bool held, const std::string& what) {
    if (!held) {
      wrong.push_back(what);
    }
  }
  void expect_near(double found, double wanted, double tolerance, const std::string& what) {
    expect(std::abs(found - wanted) <= tolerance,
           what + " is " + std::to_string(found) + ", not " + std::to_string(wanted));
  }
  void expect_text(const QString& found, const QString& wanted, const std::string& what) {
    expect(found == wanted, what + " is \"" + found.toStdString() + "\", not \"" + wanted.toStdString() + "\"");
  }
  void finish() const {
    for (const auto& line : wrong) {
      std::printf("  %s\n", line.c_str());
    }
    std::fflush(stdout);
    CHECK(wrong.empty());
  }
};

void register_carlito() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    CHECK(QFontDatabase::addApplicationFont(
              QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/carlito/Carlito-Regular.ttf")) >= 0);
    return true;
  }();
  (void)registered;
}

// One paragraph's settings as the layer stores them; `list` is the token, "-" for none.
struct Paragraph {
  const char* list{"-"};
  const char* align{"left"};
  const char* direction{"auto"};
  double first_indent{0.0};
  double start_indent{0.0};
};

QString stored_paragraphs(const QString& text, const std::vector<Paragraph>& paragraphs) {
  auto out = QStringLiteral("v6");
  int start = 0;
  const auto lines = text.split(QLatin1Char('\n'));
  for (qsizetype index = 0; index < lines.size(); ++index) {
    const auto& paragraph = paragraphs[std::min(static_cast<std::size_t>(index), paragraphs.size() - 1U)];
    const auto length = static_cast<int>(lines[index].size()) + (index + 1 < lines.size() ? 1 : 0);
    out += QStringLiteral("\n%1\t%2\t%3\t%4\t%5\t0\t0\t0\t1.2\t%6\t1\t%7")
               .arg(start)
               .arg(length)
               .arg(QLatin1String(paragraph.align))
               .arg(paragraph.first_indent)
               .arg(paragraph.start_indent)
               .arg(QLatin1String(paragraph.direction), QLatin1String(paragraph.list));
    start += length;
  }
  return out;
}

struct Kind {
  const char* name;
  bool boxed{false};
  bool photoshop{false};
  bool vertical{false};
  QTransform transform{};
  bool path{false};
};

patchy::ui::TextToolSettings settings_of(const Kind& kind, const QString& text, int size) {
  patchy::ui::TextToolSettings settings;
  settings.text = text;
  settings.family = QStringLiteral("Carlito");
  settings.size = size;
  settings.boxed = kind.boxed;
  settings.box_width = 900;
  settings.box_height = 600;
  settings.photoshop_layout = kind.photoshop;
  settings.vertical = kind.vertical;
  if (kind.path) {
    patchy::VectorPath path;
    patchy::PathSubpath line;
    for (const double x : {20.0, 880.0}) {
      patchy::PathAnchor anchor;
      anchor.anchor_x = anchor.in_x = anchor.out_x = x;
      anchor.anchor_y = anchor.in_y = anchor.out_y = 300.0;
      line.anchors.push_back(anchor);
    }
    path.subpaths.push_back(line);
    settings.path = path;
  }
  return settings;
}

patchy::ui::TextRenderPlan plan_of(const patchy::ui::TextToolSettings& settings, const QString& paragraphs) {
  return patchy::ui::build_text_render_plan(settings, Qt::black, settings.boxed ? settings.box_width : 900, paragraphs,
                                            QString(), std::nullopt, 1.0, QTransform(), 1.0);
}

double advance_of(const QString& text, double size) {
  QFont font(QStringLiteral("Carlito"));
  font.setPixelSize(static_cast<int>(size));
  font.setHintingPreference(QFont::PreferNoHinting);
  font.setStyleStrategy(QFont::ForceOutline);
  return QFontMetricsF(font).horizontalAdvance(text);
}

// The stretches of ink across the columns of an image, or its rows, in the raster's own space.
std::vector<std::pair<double, double>> ink_pieces(const patchy::ui::RenderedTextPixels& rendered, bool by_rows) {
  const auto image = patchy::ui::qimage_from_pixel_buffer(rendered.pixels).convertToFormat(QImage::Format_ARGB32);
  const auto origin = by_rows ? rendered.local_rect.top() : rendered.local_rect.left();
  std::vector<std::pair<double, double>> pieces;
  bool open = false;
  const int along = by_rows ? image.height() : image.width();
  const int across = by_rows ? image.width() : image.height();
  for (int step = 0; step <= along; ++step) {
    bool ink = false;
    for (int other = 0; step < along && other < across && !ink; ++other) {
      ink = qAlpha(by_rows ? image.pixel(other, step) : image.pixel(step, other)) > 60;
    }
    if (ink && !open) {
      pieces.emplace_back(origin + step, origin + step);
    } else if (!ink && open) {
      pieces.back().second = origin + step;
    }
    open = ink;
  }
  return pieces;
}

// What a layer shows, in document pixels.
QRect ink_rect(const patchy::Layer& layer) {
  const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
  QRect ink;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      if (qAlpha(image.pixel(x, y)) > 60) {
        ink |= QRect(x, y, 1, 1);
      }
    }
  }
  return ink.translated(layer.bounds().x, layer.bounds().y);
}

// Where the lines go: each item's text clear of the widest marker of its level by 18 px, the lines that
// wrap under its first one, and the count starting again after a plain paragraph.
void ui_text_list_lines_hang_beside_their_markers() {
  register_carlito();
  Findings findings;
  const auto text = QStringLiteral(
      "An item long enough to go on for another line in its box\nTwo\nDeeper\nDeeper too\nThree\nPlain words\nAgain");
  const std::vector<Paragraph> paragraphs = {{"list:number:0"}, {"list:number:0"}, {"list:number:1"}, {"list:number:1"},
                                             {"list:number:0"}, {"-"},             {"list:number:0"}};
  const QStringList markers = {"1.", "2.", "A.", "B.", "3.", "", "1."};
  constexpr double kGap = 18.0;
  const auto widest = [](std::initializer_list<const char*> of) {
    double width = 0.0;
    for (const auto* marker : of) {
      width = std::max(width, advance_of(QLatin1String(marker), 40.0));
    }
    return width;
  };
  const auto first_level = widest({"1.", "2.", "3."}) + kGap;
  const auto second_level = first_level + widest({"A.", "B."}) + kGap;
  for (const bool photoshop : {false, true}) {
    const auto what = std::string(photoshop ? "Photoshop box" : "box") + ", paragraph ";
    auto settings = settings_of(Kind{"", true, photoshop}, text, 40);
    settings.box_width = 420;
    const auto plan = plan_of(settings, stored_paragraphs(text, paragraphs));
    int index = 0;
    for (auto block = plan.built.document->begin(); block.isValid(); block = block.next(), ++index) {
      const auto here = what + std::to_string(index + 1);
      const auto wanted = markers[index].isEmpty() ? 0.0 : markers[index][0].isDigit() ? first_level : second_level;
      findings.expect_text(patchy::ui::list_marker_text(block), markers[index], here + ": the marker");
      int lines = 0;
      for (const auto& item : plan.line_render_items) {
        if (item.block_position != block.position()) {
          continue;
        }
        ++lines;
        const auto left = item.block_origin.x() + item.line.naturalTextRect().left();
        findings.expect_near(left, wanted, 0.75, here + ", line " + std::to_string(lines) + ": its left");
        const auto marker = patchy::ui::list_marker_on_line(block, item.line);
        findings.expect(marker.has_value() == (lines == 1 && !markers[index].isEmpty()),
                        here + ", line " + std::to_string(lines) + ": whether it has a marker");
        if (marker.has_value()) {
          findings.expect_near(item.block_origin.x() + marker->left, wanted == second_level ? first_level : 0.0, 0.75,
                               here + ": the marker's left");
        }
      }
      findings.expect(index != 0 || lines > 1, here + " does not wrap");
    }
  }

  // The indents are the paragraph's own: the marker goes by the first line's, the text beside it too, and
  // the other lines by the start indent.
  auto settings = settings_of(Kind{"", true}, text.section(QLatin1Char('\n'), 0, 0), 40);
  settings.box_width = 420;
  const auto plan = plan_of(settings, stored_paragraphs(settings.text, {{"list:number:0", "left", "auto", -12.0, 30.0}}));
  const auto offset = advance_of(QStringLiteral("1."), 40.0) + kGap;
  findings.expect(plan.line_render_items.size() > 1U, "the indented item does not wrap");
  if (plan.line_render_items.size() > 1U) {
    const auto& first = plan.line_render_items[0];
    findings.expect_near(first.line.naturalTextRect().left() + first.block_origin.x(), 18.0 + offset, 0.75,
                         "the indented item's first line");
    const auto& second = plan.line_render_items[1];
    findings.expect_near(second.line.naturalTextRect().left() + second.block_origin.x(), 30.0 + offset, 0.75,
                         "the indented item's second line");
    const auto marker = patchy::ui::list_marker_on_line(plan.built.document->begin(), first.line);
    findings.expect(marker.has_value() && std::abs(marker->left + first.block_origin.x() - 18.0) <= 0.75,
                    "the indented item's marker is not at its first line's indent");
  }
  const auto block = plan.built.document->begin();
  findings.expect_near(patchy::ui::own_paragraph_format(block).leftMargin(), 30.0, 1e-6, "the start indent of its own");

  // Ten items: every text stands clear of "10.".
  const QString ten = QStringLiteral("a\nb\nc\nd\ne\nf\ng\nh\ni\nj");
  const auto many = plan_of(settings_of(Kind{"", true}, ten, 40), stored_paragraphs(ten, {{"list:number:0"}}));
  for (const auto& item : many.line_render_items) {
    findings.expect_near(item.block_origin.x() + item.line.naturalTextRect().left(),
                         advance_of(QStringLiteral("10."), 40.0) + kGap, 0.75, "one of ten items");
  }

  // Lines of different lengths, aligned in point text: each item moves by its level's room, whatever its
  // length.
  const auto uneven = QStringLiteral("Hi\nRather longer words\nPlain");
  const auto lefts = [&](const patchy::ui::TextRenderPlan& drawn) {
    std::vector<double> out;
    for (const auto& item : drawn.line_render_items) {
      out.push_back(item.block_origin.x() + item.line.naturalTextRect().left());
    }
    return out;
  };
  for (const bool photoshop : {false, true}) {
    for (const auto* align : {"left", "center", "right"}) {
      const auto point = settings_of(Kind{"", false, photoshop}, uneven, 40);
      const auto what = std::string(photoshop ? "Photoshop point" : "point") + " text, " + align + ": item ";
      const auto moved = lefts(plan_of(
          point, stored_paragraphs(uneven, {{"list:number:0", align}, {"list:number:1", align}, {"-", align}})));
      const QFontMetricsF metrics([] {
        QFont font(QStringLiteral("Carlito"));
        font.setPixelSize(40);
        font.setHintingPreference(QFont::PreferNoHinting);
        font.setStyleStrategy(QFont::ForceOutline);
        return font;
      }());
      findings.expect(moved.size() == 3U, what + "three lines are " + std::to_string(moved.size()));
      if (moved.size() != 3U) {
        continue;
      }
      const auto lines = uneven.split(QLatin1Char('\n'));
      const double factor = align == std::string("right") ? 1.0 : align == std::string("center") ? 0.5 : 0.0;
      const auto level_0 = widest({"1."}) + kGap;
      const double offsets[] = {level_0, level_0 + widest({"A."}) + kGap};
      for (int line = 0; line < 2; ++line) {
        const auto unmoved = factor * (metrics.horizontalAdvance(lines[2]) - metrics.horizontalAdvance(lines[line]));
        findings.expect_near(moved[static_cast<std::size_t>(line)] - moved[2], unmoved + offsets[line], 1.0,
                             what + std::to_string(line + 1) + "'s place beside the plain line");
      }
    }
  }

  // An item without a letter has its marker too, also at the end. A line break inside an item starts none.
  const auto broken = QStringLiteral("One\u2028more\nTwo\n\n");
  for (const bool photoshop : {false, true}) {
    const auto drawn =
        plan_of(settings_of(Kind{"", true, photoshop}, broken, 40), stored_paragraphs(broken, {{"list:number:0"}}));
    QStringList seen;
    for (const auto& item : drawn.line_render_items) {
      const auto owner = drawn.built.document->findBlock(item.block_position);
      const auto marker = patchy::ui::list_marker_on_line(owner, item.line);
      seen << (marker.has_value() ? patchy::ui::list_marker_text(owner) : QStringLiteral("-"));
      if (item.line.textLength() > 0) {
        findings.expect_near(item.block_origin.x() + item.line.naturalTextRect().left(),
                             widest({"1.", "2.", "3.", "4."}) + kGap, 0.75, "a line of a broken item");
      }
    }
    findings.expect_text(seen.join(QLatin1Char(' ')), QStringLiteral("1. - 2. 3. 4."),
                         std::string("the markers of empty and broken items") + (photoshop ? " in Photoshop's layout" : ""));
  }
  findings.finish();
}

// The marker and the moved letters as drawn: "1." in front of "HH", in every kind of text and alignment.
void ui_text_list_markers_are_drawn_in_every_kind_of_text() {
  register_carlito();
  Findings findings;
  constexpr int kSize = 100;
  const std::vector<Kind> kinds = {{"point"},
                                   {"text box", true},
                                   {"Photoshop point", false, true},
                                   {"Photoshop box", true, true},
                                   {"turned point", false, false, false, QTransform().rotate(90.0)},
                                   {"turned Photoshop point", false, true, false, QTransform().rotate(90.0)},
                                   {"doubled Photoshop point", false, true, false, QTransform().scale(2.0, 2.0)},
                                   {"vertical point", false, false, true},
                                   {"vertical box", true, false, true},
                                   {"on a path", true, true, false, QTransform(), true}};
  const auto render = [&](const Kind& kind, const Paragraph& paragraph) {
    const auto text = QStringLiteral("HH");
    return patchy::ui::render_text_pixels_with_local_rect(settings_of(kind, text, kSize), Qt::black, 900,
                                                          stored_paragraphs(text, {paragraph}), QString(), std::nullopt,
                                                          1.0, kind.transform);
  };
  const auto advance = advance_of(QStringLiteral("1."), kSize);
  for (const auto& kind : kinds) {
    const bool by_rows = kind.vertical || std::abs(kind.transform.m12()) > 0.5;
    const auto scale = std::hypot(kind.transform.m11(), kind.transform.m12());
    const auto plain = ink_pieces(render(kind, {}), by_rows);
    const auto item = ink_pieces(render(kind, {"list:number:0"}), by_rows);
    findings.expect(plain.size() == 2U && item.size() == 4U,
                    std::string(kind.name) + ": " + std::to_string(plain.size()) + " pieces without a list, " +
                        std::to_string(item.size()) + " with one");
    if (plain.size() != 2U || item.size() != 4U) {
      continue;
    }
    // In a column each of the marker's letters takes one em.
    const auto offset = ((kind.vertical ? 2.0 * kSize : advance) + 18.0) * scale;
    findings.expect_near(item[2].first - plain[0].first, offset, 1.6 * scale, std::string(kind.name) + ": the text's move");
    findings.expect_near(item[3].first - item[2].first, plain[1].first - plain[0].first, 1.6 * scale,
                         std::string(kind.name) + ": the letters' step");
    findings.expect(item[1].second < item[2].first, std::string(kind.name) + ": the marker runs into the text");
  }

  // Point text goes as far from the click whichever way it is aligned.
  for (const bool photoshop : {false, true}) {
    for (const auto* align : {"left", "center", "right"}) {
      const Kind kind{"", false, photoshop};
      const auto what = std::string(photoshop ? "Photoshop point" : "point") + " text, " + align;
      const auto plain = render(kind, {"-", align});
      const auto item = render(kind, {"list:number:0", align});
      const auto plain_ink = ink_pieces(plain, false);
      const auto item_ink = ink_pieces(item, false);
      if (plain_ink.size() != 2U || item_ink.size() != 4U) {
        findings.expect(false, what + ": not two and four pieces");
        continue;
      }
      findings.expect_near((item_ink[2].first - item.metrics.anchor_x.value_or(0.0)) -
                               (plain_ink[0].first - plain.metrics.anchor_x.value_or(0.0)),
                           advance + 18.0, 1.6, what + ": the text's move");
    }
  }

  // Right to left the marker is at the right, its period on the text's side. ("left" is the side a line
  // starts at.)
  const Kind box{"", true};
  const auto rtl_plain = ink_pieces(render(box, {"-", "left", "rtl"}), false);
  const auto rtl_item = ink_pieces(render(box, {"list:number:0", "left", "rtl"}), false);
  findings.expect(rtl_plain.size() == 2U && rtl_item.size() == 4U, "right to left: not two and four pieces");
  if (rtl_plain.size() == 2U && rtl_item.size() == 4U) {
    findings.expect_near(rtl_plain[1].second - rtl_item[1].second, advance + 18.0, 1.6, "right to left: the text's move");
    findings.expect(rtl_item[2].second - rtl_item[2].first < rtl_item[3].second - rtl_item[3].first,
                    "right to left: the period is not beside the text");
  }
  findings.finish();
}

// One text layer, "Title", in a 72 ppi document at 100%: a point is a pixel.
struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};

  Scene(const QString& text, const std::vector<Paragraph>& paragraphs, const QString& options = QString()) {
    register_carlito();
    show_window(window);
    window.resize(1200, 860);
    CHECK(run_script(window, QStringLiteral("const d = app.newDocument(720, 480, {name: 'Lists'});\n"
                                            "d.addTextLayer('%1', {font: 'Carlito', size: 40, x: 60, y: 40,"
                                            " color: '#1040c0'%2}).name = 'Title';")
                                 .arg(QString(text).replace(QLatin1Char('\n'), QStringLiteral("\\n")), options)));
    document().print_settings().horizontal_ppi = 72.0;
    document().print_settings().vertical_ppi = 72.0;
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    auto* title = document().find_layer(layer().id());
    title->metadata()[patchy::kLayerMetadataTextParagraphRuns] = stored_paragraphs(text, paragraphs).toStdString();
    document().set_active_layer(title->id());
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
    MainWindowTestAccess::mark_active_session_saved(window);
    require_action(window, "toolTypeAction")->trigger();
    settle();
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer(const char* name = "Title") {
    const auto* found = layer_named(std::as_const(document()), name);
    CHECK(found != nullptr);
    return *found;
  }
  [[nodiscard]] QTextEdit* editor() const { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); }

  void settle() {
    QApplication::processEvents();
    if (editor() != nullptr) {
      (void)wait_for_text_editor_settled(*canvas, 3000);
    }
    CHECK(process_events_until([this] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  }
  void open() {
    MainWindowTestAccess::edit_text_layer(window, layer().id());
    settle();
    CHECK(editor() != nullptr);
  }
  void select(int anchor, int position) {
    auto cursor = editor()->textCursor();
    cursor.setPosition(anchor);
    cursor.setPosition(position, QTextCursor::KeepAnchor);
    editor()->setTextCursor(cursor);
    settle();
  }
  void press(int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QTest::keyClick(editor(), static_cast<Qt::Key>(key), modifiers);
    settle();
  }
  void type(const QString& text) {
    for (const auto character : text) {
      QTest::keyClick(editor(), character.toLatin1());
    }
    settle();
  }
  void commit() {
    send_key_press(*editor(), Qt::Key_Return, Qt::ControlModifier);
    (void)wait_for_text_editor_closed(*canvas, 3000);
    settle();
    CHECK(editor() == nullptr);
  }

  // The session's paragraphs: "name:level" each and "@3" for a start number, "-" without a list.
  [[nodiscard]] QString lists() const {
    QStringList out;
    for (auto block = editor()->document()->begin(); block.isValid(); block = block.next()) {
      out << text_of(patchy::ui::text_list_of_block(block.blockFormat()));
    }
    return out.join(QLatin1Char(' '));
  }
  // The stored layer's.
  [[nodiscard]] QString stored_lists(const char* name = "Title") {
    QStringList out;
    for (const auto& run : patchy::psd::text_paragraph_runs_from_layer(layer(name))) {
      out << text_of(run.list);
    }
    return out.join(QLatin1Char(' '));
  }
  [[nodiscard]] static QString text_of(TextList list) {
    if (list.none()) {
      return QStringLiteral("-");
    }
    const auto name = patchy::text_list_style_name(list.style);
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())) + QLatin1Char(':') +
           QString::number(list.level) + (list.start > 0 ? QLatin1Char('@') + QString::number(list.start) : QString());
  }
  // The text with a bar at the caret, or at both ends of a selection.
  [[nodiscard]] QString shown() const {
    auto text = editor()->toPlainText();
    const auto cursor = editor()->textCursor();
    text.insert(cursor.selectionEnd(), QLatin1Char('|'));
    if (cursor.hasSelection()) {
      text.insert(cursor.selectionStart(), QLatin1Char('|'));
    }
    return text.replace(QLatin1Char('\n'), QLatin1Char('/'));
  }

  // The caret as drawn, in canvas pixels.
  [[nodiscard]] QRectF caret() const {
    const auto rect = editor()->property("patchy.previewCaretRect").toRect();
    return QRectF(QPointF(editor()->viewport()->mapTo(canvas, rect.topLeft())), QSizeF(rect.size()));
  }
  void click(QPointF canvas_point) {
    auto* viewport = editor()->viewport();
    const auto place = viewport->mapFrom(canvas, canvas_point.toPoint());
    send_mouse(*viewport, QEvent::MouseButtonPress, place, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*viewport, QEvent::MouseButtonRelease, place, Qt::LeftButton, Qt::NoButton);
    settle();
  }

  // What the canvas shows of the letters' colour in a document rectangle.
  [[nodiscard]] int shown_ink(const QRect& where) const {
    const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
    const auto from = canvas->widget_position_for_document_point(where.topLeft());
    const auto to = canvas->widget_position_for_document_point(where.bottomRight());
    int ink = 0;
    for (int y = std::max(0, from.y()); y <= std::min(image.height() - 1, to.y()); ++y) {
      for (int x = std::max(0, from.x()); x <= std::min(image.width() - 1, to.x()); ++x) {
        const auto pixel = image.pixel(x, y);
        ink += qBlue(pixel) - qRed(pixel) > 60 ? 1 : 0;
      }
    }
    return ink;
  }

  // The pixels drawn in the letters' own #1040c0: nothing of the session's frame or handles. The caret
  // has that color too, so this looks until the caret has blinked away.
  [[nodiscard]] int letter_ink() const {
    const auto flash_time = QApplication::cursorFlashTime();
    const auto restore = qScopeGuard([flash_time] { QApplication::setCursorFlashTime(flash_time); });
    QApplication::setCursorFlashTime(240);  // 80 ms on, 80 ms off
    int least = std::numeric_limits<int>::max();
    for (int look = 0; look < 9; ++look) {
      const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
      int ink = 0;
      for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
          const auto pixel = image.pixel(x, y);
          ink += std::abs(qRed(pixel) - 0x10) < 8 && std::abs(qGreen(pixel) - 0x40) < 8 && std::abs(qBlue(pixel) - 0xc0) < 8;
        }
      }
      least = std::min(least, ink);
      QTest::qWait(25);
    }
    return least;
  }

  // Runs `body` in the open Paragraph panel.
  void with_panel(const std::function<void(QDialog&)>& body) {
    auto* button = window.findChild<QPushButton*>(QStringLiteral("textParagraphButton"));
    CHECK(button != nullptr);
    if (button == nullptr) {
      return;
    }
    bool ran = false;
    QTimer::singleShot(0, guarded([this, &body, &ran] {
      auto* dialog = window.findChild<QDialog*>(QStringLiteral("textParagraphDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      const auto close = qScopeGuard([dialog] { dialog->reject(); });
      body(*dialog);
      ran = true;
    }));
    button->click();
    settle();
    CHECK(ran);
  }
};

struct Panel {
  QPushButton* bullets;
  QPushButton* numbers;
  QComboBox* style;
  QSpinBox* level;
  QSpinBox* start;
  QPushButton* automatic;

  explicit Panel(QDialog& dialog)
      : bullets(dialog.findChild<QPushButton*>(QStringLiteral("textParagraphBulletsButton"))),
        numbers(dialog.findChild<QPushButton*>(QStringLiteral("textParagraphNumbersButton"))),
        style(dialog.findChild<QComboBox*>(QStringLiteral("textParagraphListCombo"))),
        level(dialog.findChild<QSpinBox*>(QStringLiteral("textParagraphListLevelSpin"))),
        start(dialog.findChild<QSpinBox*>(QStringLiteral("textParagraphListStartSpin"))),
        automatic(dialog.findChild<QPushButton*>(QStringLiteral("textParagraphListStartButton"))) {
    CHECK(bullets != nullptr && numbers != nullptr && style != nullptr && level != nullptr);
    CHECK(start != nullptr && automatic != nullptr);
  }

  void pick(TextListStyle wanted) const {
    const auto index = style->findData(static_cast<int>(wanted));
    CHECK(index >= 0);
    style->setCurrentIndex(index);
    emit style->activated(index);
  }
  // What the four controls show: the buttons that are down, the style, the level or "off".
  [[nodiscard]] QString shown() const {
    const auto name = patchy::text_list_style_name(patchy::text_list_style_from_index(style->currentData().toInt()));
    return QStringLiteral("%1%2%3 %4")
        .arg(bullets->isChecked() ? QStringLiteral("bullets ") : QString(),
             numbers->isChecked() ? QStringLiteral("numbers ") : QString(),
             QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())),
             level->isEnabled() ? QString::number(level->value()) : QStringLiteral("off"));
  }
  // The Start number row: what its field says, or "off", and "+" while its button can be clicked.
  [[nodiscard]] QString start_shown() const {
    return (start->isEnabled() ? start->text() : QStringLiteral("off")) +
           (automatic->isEnabled() ? QStringLiteral(" +") : QString());
  }
  // As typed into the field and confirmed.
  void type_start(const QString& text) const {
    auto* line = start->findChild<QLineEdit*>();
    CHECK(line != nullptr);
    if (line != nullptr) {
      line->selectAll();
      QTest::keyClicks(line, text);
      QTest::keyClick(line, Qt::Key_Return);
      QApplication::processEvents();
    }
  }
};

// Return makes the next item, and the last one ends the list; Backspace at an item's start does the same.
// The text never holds a marker, and each key is one undo step.
void ui_text_list_keys_add_and_end_items() {
  Findings findings;
  Scene scene(QStringLiteral("One\nTwo\nThree"), {{"list:number:0"}, {"list:number:1", "center"}, {"list:number:0"}});
  scene.open();
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:0"), "the opened session's lists");

  scene.select(7, 7);  // behind "Two"
  scene.press(Qt::Key_Return);
  scene.type(QStringLiteral("New"));
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/New|/Three"), "the text after Return");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:1 number:0"), "the lists after Return");

  // Return in an empty item: up a level, then out of the list, then a new paragraph.
  scene.press(Qt::Key_Return);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:1 number:1 number:0"), "an empty item");
  scene.press(Qt::Key_Return);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:1 number:0 number:0"), "one Return in it");
  scene.press(Qt::Key_Return);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:1 - number:0"), "two Returns in it");
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/New/|/Three"), "the text after them");
  const auto font = scene.editor()->currentCharFormat().font();
  scene.press(Qt::Key_Return);
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/New//|/Three"), "the text after a third");
  findings.expect(scene.editor()->currentCharFormat().font() == font &&
                      scene.editor()->textCursor().blockFormat().alignment().testFlag(Qt::AlignHCenter),
                  "the paragraph after an empty one lost its font or its alignment");
  scene.press(Qt::Key_Z, Qt::ControlModifier);
  scene.press(Qt::Key_Z, Qt::ControlModifier);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:1 number:0 number:0"), "two undos");
  scene.press(Qt::Key_Z, Qt::ControlModifier);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:1 number:1 number:1 number:0"), "three undos");

  // Backspace at the start of "Two": up a level, out of the list, then onto the line above.
  scene.select(4, 4);
  scene.press(Qt::Key_Backspace);
  scene.press(Qt::Key_Backspace);
  findings.expect_text(scene.shown(), QStringLiteral("One/|Two/New//Three"), "the text after two Backspaces");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 - number:1 number:1 number:0"), "their lists");
  scene.press(Qt::Key_Backspace);
  findings.expect_text(scene.shown(), QStringLiteral("One|Two/New//Three"), "the text after a third Backspace");
  // With letters selected it deletes them, as everywhere.
  scene.select(0, 3);
  scene.press(Qt::Key_Backspace);
  findings.expect_text(scene.shown(), QStringLiteral("|Two/New//Three"), "Backspace over a selection");
  findings.expect(scene.lists().startsWith(QStringLiteral("number:0 ")), "Backspace over a selection ends the item");

  scene.commit();
  findings.expect_text(QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText)),
                       QStringLiteral("Two\nNew\n\nThree"), "the layer's text");
  findings.expect_text(scene.stored_lists(), QStringLiteral("number:0 number:1 number:1 number:0"), "the layer's lists");
  findings.finish();
}

// A session shows the markers the layer has, keeps its caret beside them, and answers a click on one.
void ui_text_list_session_shows_markers_and_takes_clicks_on_them() {
  Findings findings;
  Scene scene(QStringLiteral("First words of an item that wraps\nNext"), {{"list:number:0"}},
              QStringLiteral(", box: {width: 360, height: 300}"));
  // Inside the box, whose outline a session draws.
  const QRect markers(63, 43, static_cast<int>(advance_of(QStringLiteral("1."), 40.0)) + 4, 290);
  const auto committed = scene.shown_ink(markers);
  findings.expect(committed > 60, "the layer shows no markers");
  scene.open();
  const auto in_session = scene.shown_ink(markers);
  findings.expect(std::abs(in_session - committed) <= committed / 5 + 8,
                  "the session shows " + std::to_string(in_session) + " px of markers, the layer " +
                      std::to_string(committed));

  const auto text_left = 60.0 + advance_of(QStringLiteral("2."), 40.0) + 18.0;
  const auto canvas_x = [&](double x) {
    return static_cast<double>(scene.canvas->widget_position_for_document_point(QPoint(static_cast<int>(x), 0)).x());
  };
  const int next = static_cast<int>(scene.editor()->toPlainText().indexOf(QStringLiteral("Next")));
  for (const int start : {0, next}) {
    scene.select(start, start);
    const auto caret = scene.caret();
    findings.expect_near(caret.center().x(), canvas_x(text_left), 2.5, "the caret at " + std::to_string(start));
    scene.select(3, 3);
    scene.click(QPointF(canvas_x(68.0), caret.center().y()));
    findings.expect(scene.editor()->textCursor().position() == start,
                    "a click on the marker at " + std::to_string(start) + " goes to " +
                        std::to_string(scene.editor()->textCursor().position()));
  }
  // The room under a marker belongs to the line beside it.
  scene.select(0, 0);
  const auto first = scene.caret();
  scene.press(Qt::Key_Down);
  const auto second_start = scene.editor()->textCursor().position();
  findings.expect(second_start > 0 && second_start < next, "Down from the first line goes to " + std::to_string(second_start));
  // At the wrap itself the caret is drawn behind the line above, in every text. One letter on, it is beside
  // the one letter on in the first line.
  scene.press(Qt::Key_Right);
  const auto second = scene.caret();
  findings.expect(second.center().y() > first.center().y() + 20.0, "the caret does not go down a line");
  findings.expect(second.center().x() > first.center().x() && second.center().x() < first.center().x() + 40.0,
                  "the item's second line does not hang under its first");
  scene.select(next, next);
  scene.click(QPointF(canvas_x(68.0), second.center().y()));
  findings.expect(scene.editor()->textCursor().position() == second_start, "a click under the marker misses its line");

  // Nothing changed, so nothing is written.
  scene.commit();
  findings.expect_text(scene.stored_lists(), QStringLiteral("number:0 number:0"), "the lists after a look");
  findings.finish();
}

// Shift+Return breaks the line inside an item: no marker, no number, and it stays so in the layer, in a PSD
// and in the next session.
void ui_text_list_line_break_stays_inside_its_item() {
  Findings findings;
  Scene scene(QStringLiteral("One\nTwo"), {{"list:number:0"}});
  scene.open();
  scene.select(3, 3);
  const auto first = scene.caret();
  scene.press(Qt::Key_Return, Qt::ShiftModifier);
  const auto below = scene.caret();
  findings.expect(below.top() > first.top() + 20.0, "the caret is not on a new line");
  findings.expect(below.left() < first.left() - 20.0, "the caret is not at the new line's start");
  scene.type(QStringLiteral("more"));
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0"), "the lists after Shift+Return");
  scene.select(4, 4);
  findings.expect_near(scene.caret().top(), below.top(), 1.0, "the caret in front of the new line");
  scene.press(Qt::Key_End);
  findings.expect_text(scene.shown(), QStringLiteral("One/more|/Two"), "End on the new line");
  scene.press(Qt::Key_Up);
  findings.expect_text(scene.shown(), QStringLiteral("One|/more/Two"), "Up from it");
  scene.commit();
  const auto wanted = QStringLiteral("One\u2028more\nTwo");
  const auto text = [&scene] {
    return QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText));
  };
  findings.expect_text(text(), wanted, "the layer's text");
  findings.expect_text(scene.stored_lists(), QStringLiteral("number:0 number:0"), "the layer's lists");
  const auto ink = ink_rect(scene.layer());

  const auto psd_path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("text_list_break.psd"));
  ensure_artifact_dir();
  const auto clean_up = qScopeGuard([&] { QFile::remove(psd_path); });
  CHECK(run_script(scene.window,
                   QStringLiteral("if (!app.activeDocument.saveAs('%1')) throw new Error('psd');\n"
                                  "const o = app.open('%1');\n"
                                  "o.activeLayer = o.layers.find(l => l.name === 'Title');\n"
                                  "if (o.activeLayer.text !== 'One\\u2028more\\nTwo') throw new Error('text');\n"
                                  "o.activeLayer.rerenderText();")
                       .arg(psd_path)));
  scene.canvas = require_canvas(scene.window);
  scene.settle();
  findings.expect_text(text(), wanted, "the reopened text");
  findings.expect_text(scene.stored_lists(), QStringLiteral("number:0 number:0"), "the reopened lists");
  const auto again = ink_rect(scene.layer());
  findings.expect(again == ink, "the reopened layer is drawn " + std::to_string(again.width()) + " x " +
                                    std::to_string(again.height()) + ", not " + std::to_string(ink.width()) + " x " +
                                    std::to_string(ink.height()));
  scene.open();
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0"), "the next session's lists");
  scene.select(0, 0);
  scene.commit();
  findings.expect_text(text(), wanted, "the text after a look");
  findings.finish();
}

// The keys that go by lines follow the drawn ones, which are shorter than the editor's own by the
// marker's room.
void ui_text_list_line_keys_follow_the_drawn_lines() {
  Findings findings;
  const auto text = QStringLiteral("Several short words that go on and on over a few lines of one item\nEnd");
  const QString options = QStringLiteral(", box: {width: 330, height: 420}");
  Scene scene(text, {{"list:number001:0"}}, options);
  auto settings = settings_of(Kind{"", true}, text, 40);
  settings.box_width = 330;
  settings.box_height = 420;
  const auto plan = plan_of(settings, stored_paragraphs(text, {{"list:number001:0"}}));
  std::vector<std::pair<int, int>> lines;
  for (const auto& item : plan.line_render_items) {
    const auto start = item.block_position + item.line.textStart();
    lines.emplace_back(start, start + item.line.textLength());
  }
  findings.expect(lines.size() >= 5U, "the item has " + std::to_string(lines.size()) + " lines");
  scene.open();
  const auto position = [&scene] { return scene.editor()->textCursor().position(); };
  const auto line_of = [&lines](int at) {
    for (std::size_t index = 0; index < lines.size(); ++index) {
      if (at >= lines[index].first && (at < lines[index].second || index + 2U >= lines.size())) {
        if (at <= lines[index].second) {
          return static_cast<int>(index);
        }
      }
    }
    return -1;
  };
  for (std::size_t index = 0; index < lines.size(); ++index) {
    const auto what = "line " + std::to_string(index + 1U) + ": ";
    const auto middle = lines[index].first + (lines[index].second - lines[index].first) / 2;
    const bool wraps = index + 2U < lines.size();
    scene.select(middle, middle);
    scene.press(Qt::Key_Home);
    findings.expect(position() == lines[index].first, what + "Home goes to " + std::to_string(position()));
    scene.press(Qt::Key_End);
    findings.expect(position() == lines[index].second - (wraps ? 1 : 0), what + "End goes to " + std::to_string(position()));
    scene.select(middle, middle);
    scene.press(Qt::Key_Home, Qt::ShiftModifier);
    const auto cursor = scene.editor()->textCursor();
    findings.expect(cursor.selectionStart() == lines[index].first && cursor.selectionEnd() == middle,
                    what + "Shift+Home selects " + std::to_string(cursor.selectionStart()) + " to " +
                        std::to_string(cursor.selectionEnd()));
  }
  // Down line by line and back up, to the place it began.
  const int start = lines[0].first + 4;
  scene.select(start, start);
  for (std::size_t index = 1; index < lines.size(); ++index) {
    scene.press(Qt::Key_Down);
    findings.expect(line_of(position()) == static_cast<int>(index),
                    "Down " + std::to_string(index) + " times is at " + std::to_string(position()));
  }
  const auto last = position();
  scene.press(Qt::Key_Down);
  findings.expect(position() == last, "Down on the last line goes to " + std::to_string(position()));
  for (std::size_t index = lines.size() - 1U; index-- > 0U;) {
    scene.press(Qt::Key_Up);
    findings.expect(line_of(position()) == static_cast<int>(index),
                    "back up to line " + std::to_string(index + 1U) + " is at " + std::to_string(position()));
  }
  findings.expect(position() == start, "back up is at " + std::to_string(position()) + ", not " + std::to_string(start));
  scene.press(Qt::Key_Down, Qt::ShiftModifier);
  findings.expect(scene.editor()->textCursor().anchor() == start && line_of(position()) == 1, "Shift+Down selects no line");
  findings.finish();
}

// In a session the panel sets the paragraphs the selection touches, one undo step a change, and shows the
// caret's paragraph.
void ui_text_list_panel_sets_the_touched_paragraphs() {
  Findings findings;
  // The other kept settings of a paragraph stay.
  Scene scene(QStringLiteral("One\nTwo\nThree\nFour"), {{"hyphenate"}, {"-"}, {"everyline"}, {"-"}});
  scene.open();
  const auto kept = [&scene] {
    QStringList out;
    for (auto block = scene.editor()->document()->begin(); block.isValid(); block = block.next()) {
      const auto tokens = block.blockFormat().property(patchy::ui::kTextBlockPhotoshopSettingsProperty).toString();
      out << (tokens.isEmpty() ? QStringLiteral("-") : tokens);
    }
    return out.join(QLatin1Char(' '));
  };
  scene.select(1, 9);  // from "One" into "Three"
  scene.with_panel([&](QDialog& dialog) {
    const Panel panel(dialog);
    findings.expect_text(panel.shown(), QStringLiteral("none off"), "the panel without a list");
    panel.numbers->click();
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 number:0 -"), "the numbers button");
    findings.expect_text(kept(), QStringLiteral("hyphenate,list:number:0 list:number:0 everyline,list:number:0 -"),
                         "the other settings");
    findings.expect_text(panel.shown(), QStringLiteral("numbers number 1"), "the panel with numbers");
    scene.press(Qt::Key_Z, Qt::ControlModifier);
    findings.expect_text(kept(), QStringLiteral("hyphenate - everyline -"), "one undo");
    scene.select(1, 9);
    panel.numbers->click();

    scene.select(5, 5);
    panel.level->setValue(3);
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("number:0 number:2 number:0 -"), "the level");
    save_widget_artifact("text_list_paragraph_panel", dialog);
    save_widget_artifact("text_list_session", *scene.canvas);
    panel.pick(TextListStyle::Square);
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("number:0 square:2 number:0 -"), "the style keeps the level");
    findings.expect_text(panel.shown(), QStringLiteral("bullets square 3"), "the panel at the square");
    scene.select(0, 0);
    findings.expect_text(panel.shown(), QStringLiteral("numbers number 1"), "the panel at the first item");

    // Both kinds are selected: the bullets button makes them all bullets, and then takes them off.
    scene.select(0, 9);
    panel.bullets->click();
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("bullet:0 bullet:2 bullet:0 -"), "the bullets button");
    panel.bullets->click();
    scene.settle();
    findings.expect_text(kept(), QStringLiteral("hyphenate - everyline -"), "the bullets button again");
    findings.expect_text(panel.shown(), QStringLiteral("none off"), "the panel after it");
    panel.pick(TextListStyle::LowerRoman);
    scene.settle();
    panel.pick(TextListStyle::None);
    scene.settle();
    findings.expect_text(kept(), QStringLiteral("hyphenate - everyline -"), "No list");
  });
  findings.finish();
}

// With no session it sets every paragraph of the selected text layers, in one undo step, and leaves the
// indents alone: the room of the markers is not one.
void ui_text_list_panel_sets_selected_layers() {
  Findings findings;
  Scene scene(QStringLiteral("One\nTwo"), {{"-", "left", "auto", 6.0, 20.0}});
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.addTextLayer('Three\\nFour', {font: 'Carlito',"
                                                " size: 30, x: 60, y: 260}).name = 'Other';")));
  MainWindowTestAccess::select_layers(scene.window, {scene.layer().id(), scene.layer("Other").id()}, scene.layer().id());
  scene.settle();
  const auto depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
  const auto before = scene.layer().bounds();
  scene.with_panel([&](QDialog& dialog) {
    const Panel panel(dialog);
    auto* start = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("textParagraphStartIndentSpin"));
    CHECK(start != nullptr);
    panel.pick(TextListStyle::UpperAlpha);
    scene.settle();
    findings.expect_text(panel.shown(), QStringLiteral("numbers upperAlpha 1"), "the panel");
    findings.expect(start != nullptr && std::abs(start->value() - 20.0) < 0.01, "the start indent shown is not its own");
  });
  for (const auto* name : {"Title", "Other"}) {
    findings.expect_text(scene.stored_lists(name), QStringLiteral("upperAlpha:0 upperAlpha:0"), name);
  }
  findings.expect(MainWindowTestAccess::active_session_undo_depth(scene.window) == depth + 1U, "not one undo step");
  const auto runs = patchy::psd::text_paragraph_runs_from_layer(scene.layer());
  findings.expect(!runs.empty() && std::abs(runs[0].start_indent - 20.0) < 0.01 &&
                      std::abs(runs[0].first_line_indent - 6.0) < 0.01,
                  "the indents changed");
  findings.expect(scene.layer().bounds().width > before.width, "the layer shows no markers");
  MainWindowTestAccess::undo(scene.window);
  scene.settle();
  findings.expect_text(scene.stored_lists(), QStringLiteral("- -"), "the lists after Undo");
  findings.expect(scene.layer().bounds().width == before.width, "Undo leaves the markers");
  findings.finish();
}

// Typing into a session that holds one empty paragraph without a list, over and over.
struct Typing {
  Scene& scene;

  // One key a character, whatever the letter: QTest's own clicks know Latin letters only.
  void keys(const QString& text) const {
    for (const auto character : text) {
      QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(character));
      QApplication::sendEvent(scene.editor(), &press);
      QKeyEvent release(QEvent::KeyRelease, 0, Qt::NoModifier, QString(character));
      QApplication::sendEvent(scene.editor(), &release);
    }
    QApplication::processEvents();
  }
  void compose(const QString& preedit, const QString& committed) const {
    QInputMethodEvent event(preedit, {});
    event.setCommitString(committed);
    QApplication::sendEvent(scene.editor(), &event);
    QApplication::processEvents();
  }
  void paste(const QString& text) const {
    auto* data = new QMimeData;
    data->setText(text);
    QApplication::clipboard()->setMimeData(data);
    QTest::keyClick(scene.editor(), Qt::Key_V, Qt::ControlModifier);
    QApplication::processEvents();
  }
  void key(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) const {
    QTest::keyClick(scene.editor(), key, modifiers);
    QApplication::processEvents();
  }
  void undo() const { key(Qt::Key_Z, Qt::ControlModifier); }
  // By keys, so that what is typed next keeps the format of the letters that go.
  void clear() const {
    key(Qt::Key_A, Qt::ControlModifier);
    key(Qt::Key_Backspace);
    QTextCursor cursor(scene.editor()->document()->firstBlock());
    auto plain = cursor.blockFormat();
    patchy::ui::set_text_list_of_block(plain, {});
    cursor.setBlockFormat(plain);
    QApplication::processEvents();
  }
  // The text with a bar at the caret, and the lists.
  [[nodiscard]] QString now() const { return scene.shown() + QStringLiteral("  ") + scene.lists(); }
};

// A mark and a space at the start of a paragraph are taken out and the paragraph gets the mark's list.
// Everything else that is typed stays as it is.
void ui_text_list_starts_from_a_typed_mark() {
  Findings findings;
  Scene scene(QStringLiteral("One"), {{"-"}});
  scene.open();
  const Typing typing{scene};
  const std::vector<std::pair<QString, const char*>> marks = {
      {QStringLiteral("-"), "dash"},        {QStringLiteral("*"), "bullet"},      {QString(QChar(0x2022)), "bullet"},
      {QStringLiteral("1."), "number"},     {QStringLiteral("1)"), "number"},     {QStringLiteral("01."), "number01"},
      {QStringLiteral("001)"), "number001"}, {QStringLiteral("a."), "lowerAlpha"}, {QStringLiteral("a)"), "lowerAlpha"},
      {QStringLiteral("A)"), "upperAlpha"}, {QStringLiteral("i."), "lowerRoman"}, {QStringLiteral("I)"), "upperRoman"},
  };
  for (const auto& [mark, style] : marks) {
    const auto list = QLatin1String(style) + QStringLiteral(":0");
    typing.clear();
    typing.keys(mark);
    findings.expect_text(typing.now(), mark + QStringLiteral("|  -"), mark.toStdString() + " alone");
    typing.keys(QStringLiteral(" "));
    findings.expect_text(typing.now(), QStringLiteral("|  ") + list, mark.toStdString() + " and a space");
    typing.keys(QStringLiteral("- b"));
    findings.expect_text(typing.now(), QStringLiteral("- b|  ") + list, mark.toStdString() + " and more");
  }
  for (const auto& text :
       {QStringLiteral("2. x"), QStringLiteral("4. x"), QStringLiteral("10. x"), QStringLiteral("b. x"),
        QStringLiteral("A. Smith"), QStringLiteral("I. Newton"), QStringLiteral("+ x"), QStringLiteral("> x"),
        QStringLiteral("-- x"), QStringLiteral("1 x"), QStringLiteral("(1) x"), QStringLiteral("1.5 x"),
        QStringLiteral(" - x"), QStringLiteral("-x - y"), QStringLiteral("a b"), QStringLiteral("\t- x"),
        QString(QChar(0x2013)) + QStringLiteral(" x"), QString(QChar(0xff11)) + QChar(0xff0e) + QStringLiteral(" x"),
        QString(QChar(0x30fb)) + QStringLiteral(" x"), QStringLiteral("-") + QChar(0x3000) + QStringLiteral("x")}) {
    typing.clear();
    typing.keys(text);
    findings.expect_text(typing.now(), text + QStringLiteral("|  -"), "\"" + text.toStdString() + "\"");
  }
  // A mark that was corrected is still a typed one.
  typing.clear();
  typing.keys(QStringLiteral("2"));
  typing.key(Qt::Key_Backspace);
  typing.keys(QStringLiteral("1. x"));
  findings.expect_text(typing.now(), QStringLiteral("x|  number:0"), "a corrected mark");
  // The next paragraph starts anew, also after a list has ended.
  typing.key(Qt::Key_Return);
  typing.key(Qt::Key_Return);
  typing.keys(QStringLiteral("plain"));
  typing.key(Qt::Key_Return);
  typing.keys(QStringLiteral("* y"));
  findings.expect_text(typing.now(), QStringLiteral("x/plain/y|  number:0 - bullet:0"), "the next paragraphs");
  // In front of words, and never inside a paragraph, behind a line break or in an item.
  scene.select(2, 2);
  typing.keys(QStringLiteral("- "));
  findings.expect_text(typing.now(), QStringLiteral("x/|plain/y  number:0 dash:0 bullet:0"), "in front of words");
  scene.select(0, 0);
  typing.keys(QStringLiteral("- "));
  findings.expect_text(typing.now(), QStringLiteral("- |x/plain/y  number:0 dash:0 bullet:0"), "in an item");
  typing.clear();
  typing.keys(QStringLiteral("ab"));
  typing.key(Qt::Key_Left);
  typing.keys(QStringLiteral("- "));
  typing.key(Qt::Key_End);
  typing.key(Qt::Key_Return, Qt::ShiftModifier);
  typing.keys(QStringLiteral("- "));
  findings.expect_text(scene.lists(), QStringLiteral("-"), "inside a paragraph and behind a line break");
  // Over selected letters it is typed as well.
  typing.clear();
  typing.keys(QStringLiteral("word"));
  scene.select(0, 4);
  typing.keys(QStringLiteral("1. x"));
  findings.expect_text(typing.now(), QStringLiteral("x|  number:0"), "typed over a word");

  // The look of the mark stays for what is typed next and for the marker of an item without letters.
  typing.clear();
  auto bold = scene.editor()->currentCharFormat();
  bold.setFontUnderline(true);
  bold.setForeground(QColor(200, 30, 30));
  scene.editor()->setCurrentCharFormat(bold);
  typing.keys(QStringLiteral("- "));
  const auto marker = scene.editor()->document()->begin().charFormat();
  findings.expect(marker.fontUnderline() && marker.foreground().color() == QColor(200, 30, 30),
                  "the empty item's marker lost the look");
  typing.keys(QStringLiteral("x"));
  const auto letter = scene.editor()->textCursor().charFormat();
  findings.expect(letter.fontUnderline() && letter.foreground().color() == QColor(200, 30, 30) &&
                      letter.font().pixelSize() == bold.font().pixelSize(),
                  "the first letter lost the look");

  // What the layer and a PSD get.
  typing.clear();
  typing.keys(QStringLiteral("1. Milk"));
  typing.key(Qt::Key_Return);
  typing.keys(QStringLiteral("Bread"));
  scene.commit();
  const auto stored = [&] {
    return QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText)).replace(QLatin1Char('\n'), QLatin1Char('/')) +
           QStringLiteral("  ") + scene.stored_lists();
  };
  findings.expect_text(stored(), QStringLiteral("Milk/Bread  number:0 number:0"), "the layer");
  ensure_artifact_dir();
  const auto path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("text_list_typed.psd"));
  CHECK(run_script(scene.window, QStringLiteral("if (!app.activeDocument.saveAs('%1')) throw new Error('psd');\n"
                                                "app.open('%1');")
                                     .arg(path)));
  scene.settle();
  findings.expect_text(stored(), QStringLiteral("Milk/Bread  number:0 number:0"), "the saved file");
  findings.finish();
}

// One Undo brings back what was typed, without a list, and typing on starts none. The mark typed anew does.
void ui_text_list_undo_brings_the_typed_mark_back() {
  Findings findings;
  Scene scene(QStringLiteral("One"), {{"-"}});
  scene.open();
  const Typing typing{scene};
  typing.clear();
  typing.keys(QStringLiteral("- "));
  findings.expect_text(typing.now(), QStringLiteral("|  dash:0"), "the list");
  typing.undo();
  findings.expect_text(typing.now(), QStringLiteral("- |  -"), "one Undo");
  typing.key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  findings.expect_text(typing.now(), QStringLiteral("|  dash:0"), "Redo");
  typing.undo();
  findings.expect_text(typing.now(), QStringLiteral("- |  -"), "Undo again");
  typing.keys(QStringLiteral(" x - y"));
  findings.expect_text(typing.now(), QStringLiteral("-  x - y|  -"), "typing on");

  typing.clear();
  typing.keys(QStringLiteral("1. "));
  typing.undo();
  typing.key(Qt::Key_Backspace);
  typing.keys(QStringLiteral(" "));
  findings.expect_text(typing.now(), QStringLiteral("1. |  -"), "the space typed again");
  typing.key(Qt::Key_Return);
  typing.keys(QStringLiteral("1. "));
  findings.expect_text(typing.now(), QStringLiteral("1. /|  - number:0"), "a mark in the next paragraph");
  typing.undo();
  typing.undo();
  findings.expect(!typing.now().contains(QStringLiteral("number")), "two Undos leave a list");

  typing.clear();
  typing.keys(QStringLiteral("* "));
  typing.undo();
  typing.key(Qt::Key_Backspace);
  typing.key(Qt::Key_Backspace);
  typing.keys(QStringLiteral("* "));
  findings.expect_text(typing.now(), QStringLiteral("|  bullet:0"), "the mark typed anew");
  // Backspace in the new item is the usual key: out of the list.
  typing.key(Qt::Key_Backspace);
  findings.expect_text(typing.now(), QStringLiteral("|  -"), "Backspace in the new item");

  // Undone and applied, the layer has the characters.
  typing.clear();
  typing.keys(QStringLiteral("* "));
  typing.undo();
  typing.keys(QStringLiteral("Terms apply"));
  scene.commit();
  findings.expect_text(QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText)),
                       QStringLiteral("* Terms apply"), "the layer's text");
  findings.expect_text(scene.stored_lists(), QStringLiteral("-"), "the layer's lists");
  findings.finish();
}

// Pasted, composed and programmatic text starts no list; what an input method commits letter by letter does,
// and a composition is left alone.
void ui_text_list_starts_from_typed_letters_only() {
  Findings findings;
  Scene scene(QStringLiteral("One"), {{"-"}});
  scene.open();
  const Typing typing{scene};
  typing.clear();
  typing.paste(QStringLiteral("- "));
  findings.expect_text(typing.now(), QStringLiteral("- |  -"), "a pasted mark and space");
  typing.clear();
  typing.paste(QStringLiteral("1. Milk\n2. Bread"));
  findings.expect_text(typing.now(), QStringLiteral("1. Milk/2. Bread|  - -"), "a pasted list");
  typing.clear();
  typing.paste(QStringLiteral("-"));
  typing.keys(QStringLiteral(" x"));
  findings.expect_text(typing.now(), QStringLiteral("- x|  -"), "a space behind a pasted mark");
  typing.clear();
  typing.keys(QStringLiteral("1"));
  typing.paste(QStringLiteral("."));
  typing.keys(QStringLiteral(" x"));
  findings.expect_text(typing.now(), QStringLiteral("1. x|  -"), "a mark pasted in part");
  typing.clear();
  scene.editor()->insertPlainText(QStringLiteral("-"));
  typing.keys(QStringLiteral(" x"));
  findings.expect_text(typing.now(), QStringLiteral("- x|  -"), "a space behind an inserted mark");

  typing.clear();
  typing.compose(QString(), QStringLiteral("-"));
  typing.compose(QString(), QStringLiteral(" "));
  findings.expect_text(typing.now(), QStringLiteral("|  dash:0"), "an input method's letters");
  typing.undo();
  findings.expect_text(typing.now(), QStringLiteral("- |  -"), "and Undo");
  typing.clear();
  typing.compose(QStringLiteral("1."), QString());
  typing.compose(QString(), QStringLiteral("1."));
  typing.keys(QStringLiteral(" "));
  findings.expect_text(typing.now(), QStringLiteral("|  number:0"), "a composed mark and a space key");
  typing.clear();
  typing.compose(QString(), QStringLiteral("- "));
  findings.expect_text(typing.now(), QStringLiteral("- |  -"), "a phrase committed whole");
  for (const auto& mark : {QString(QChar(0xff11)) + QChar(0xff0e), QString(QChar(0x30fb)), QString(QChar(0xff0d))}) {
    for (const auto space : {QChar(0x3000), QChar(0x0020)}) {
      typing.clear();
      typing.compose(QString(), mark);
      typing.compose(QString(), QString(space));
      findings.expect_text(typing.now(), mark + space + QStringLiteral("|  -"), "a full-width mark");
    }
  }
  // A composition that goes on behind the space keeps its letters.
  typing.clear();
  typing.keys(QStringLiteral("-"));
  typing.compose(QStringLiteral("k"), QStringLiteral(" "));
  findings.expect_text(typing.now(), QStringLiteral("- |  -"), "a space with a composition behind it");
  findings.expect(scene.editor()->textCursor().block().layout()->preeditAreaText() == QStringLiteral("k"),
                  "the composition is gone");
  typing.compose(QString(), QString(QChar(0x304b)));
  findings.expect_text(typing.now(), QStringLiteral("- ") + QChar(0x304b) + QStringLiteral("|  -"), "its end");
  findings.finish();
}

// The same in every kind of text, except a fitted one, which has no lists: there the characters stay.
void ui_text_list_starts_while_typing_in_every_kind_of_text() {
  Findings findings;
  const std::vector<std::pair<QString, const char*>> kinds = {
      {QStringLiteral(", box: {width: 360, height: 300}"), "box"},
      {QStringLiteral(", orientation: 'vertical'"), "vertical"},
      {QStringLiteral(", box: {width: 360, height: 300}, paragraph: {direction: 'rtl'}"), "right to left"},
      {QStringLiteral(", path: {subpaths: [{closed: false, anchors: [{x: 60, y: 300}, {x: 600, y: 200}]}]}"), "path"},
      {QStringLiteral(", fitLines: true"), "fitted"},
  };
  for (const auto& [options, name] : kinds) {
    const bool fitted = name == std::string("fitted");
    const bool rtl = name == std::string("right to left");
    Scene scene(QStringLiteral("One"), {{"-", "left", rtl ? "rtl" : "auto"}}, options);
    scene.open();
    const Typing typing{scene};
    typing.clear();
    scene.settle();
    findings.expect(scene.letter_ink() == 0, std::string(name) + ": letters are left in the emptied text");
    typing.keys(QStringLiteral("1. "));
    findings.expect_text(typing.now(), fitted ? QStringLiteral("1. |  -") : QStringLiteral("|  number:0"), name);
    // The marker is all there is to see, in the color the letters have.
    scene.settle();
    const auto ink = scene.letter_ink();
    findings.expect(ink > 40, std::string(name) + ": an item without letters shows " + std::to_string(ink) + " px");
    typing.undo();
    typing.undo();
    typing.clear();
    typing.keys(QStringLiteral("1. Word"));
    scene.commit();
    findings.expect_text(QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText)),
                         fitted ? QStringLiteral("1. Word") : QStringLiteral("Word"), std::string(name) + ": the text");
    findings.expect_text(scene.stored_lists(), fitted ? QStringLiteral("-") : QStringLiteral("number:0"),
                         std::string(name) + ": the lists");
  }

  {
    Scene scene(QStringLiteral("One"), {{"-"}});
    scene.open();
    const Typing typing{scene};
    typing.clear();
    typing.keys(QStringLiteral("1. "));
    scene.settle();
    const auto alone = scene.caret();
    const auto marker = scene.letter_ink();
    typing.keys(QStringLiteral("o"));
    scene.settle();
    findings.expect_near(scene.caret().center().x() - alone.center().x(), advance_of(QStringLiteral("o"), 40.0), 2.5,
                         "from the caret beside the only marker to the one after a letter");
    findings.expect_near(scene.caret().center().y(), alone.center().y(), 2.0, "its line");
    findings.expect(marker > 0 && scene.letter_ink() > marker, "the marker is gone or has another color beside the first letter");
  }

  // The Type Mask tool takes the marker into its selection, as from the panel.
  Scene scene(QStringLiteral("One"), {{"-"}});
  require_action(scene.window, "toolTypeMaskAction")->trigger();
  const auto place = scene.canvas->widget_position_for_document_point(QPoint(100, 250));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, place, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, place, Qt::LeftButton, Qt::NoButton);
  scene.settle();
  CHECK(scene.editor() != nullptr);
  if (scene.editor() != nullptr) {
    Typing{scene}.keys(QStringLiteral("- Word"));
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("dash:0"), "the Type Mask session");
    scene.commit();
    findings.expect(scene.canvas->has_selection(), "the Type Mask tool selected nothing");
  }
  findings.finish();
}

// Preferences > Tools "Start bulleted and numbered lists while typing" (input/startListsWhileTyping): on
// unless it was turned off, stored, and read again by the next window. The Paragraph panel shows a list
// that began while it was open.
void ui_text_list_typing_preference() {
  Findings findings;
  const auto key = QStringLiteral("input/startListsWhileTyping");
  SettingsValueRestorer restore(key);
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(key);
    settings.sync();
  }
  const auto typed = [](Scene& scene) {
    scene.open();
    const Typing typing{scene};
    typing.clear();
    typing.keys(QStringLiteral("1. x"));
    const auto now = typing.now();
    scene.commit();
    return now;
  };
  // What the box showed before it was set to `on`.
  const auto set_preference = [&](Scene& scene, bool on, const char* picture) {
    std::optional<bool> shown;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      const auto close = qScopeGuard([dialog] { dialog->accept(); });
      CHECK(select_preferences_page(*dialog, QStringLiteral("Tools")));
      auto* check = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesStartListsWhileTypingCheck"));
      CHECK(check != nullptr);
      if (check != nullptr) {
        shown = check->isChecked();
        check->setChecked(on);
        QApplication::processEvents();
        save_widget_artifact(picture, *dialog);
      }
    }));
    require_action(scene.window, "filePreferencesAction")->trigger();
    scene.settle();
    return shown;
  };
  {
    Scene scene(QStringLiteral("One"), {{"-"}});
    findings.expect_text(typed(scene), QStringLiteral("x|  number:0"), "a clean profile");
    scene.open();
    Typing{scene}.clear();
    scene.with_panel([&](QDialog& dialog) {
      Typing{scene}.keys(QStringLiteral("* x"));
      scene.settle();
      findings.expect_text(Panel(dialog).shown(), QStringLiteral("bullets bullet 1"), "the open panel");
    });
    scene.commit();
    findings.expect(set_preference(scene, false, "text_list_preference") == std::optional(true), "the box is not ticked");
    findings.expect_text(typed(scene), QStringLiteral("1. x|  -"), "turned off");
    findings.expect(patchy::ui::app_settings().value(key, true).toBool() == false, "off is not stored");
  }
  {
    Scene scene(QStringLiteral("One"), {{"-"}});
    findings.expect_text(typed(scene), QStringLiteral("1. x|  -"), "turned off, in the next window");
    findings.expect(set_preference(scene, true, "text_list_preference_again") == std::optional(false),
                    "the next window's box is ticked");
    findings.expect_text(typed(scene), QStringLiteral("x|  number:0"), "turned on again");
  }
  findings.finish();
}

// A start number is one item's: no line break, however it is put in, gives it to the next one, and it goes
// with its item. Each key is one undo step.
void ui_text_list_start_number_stays_with_its_item() {
  Findings findings;
  const auto text = QStringLiteral("One\nTwo\nPlain\nThree\nFour");
  Scene scene(text, {{"list:number:0"}, {"list:number:0"}, {"-"}, {"list:number:0,liststart:3"}, {"list:number:0"}});
  scene.open();
  const auto before = QStringLiteral("number:0 number:0 - number:0@3 number:0");
  findings.expect_text(scene.lists(), before, "the opened session's lists");
  const auto undone = [&](const std::string& what) {
    scene.press(Qt::Key_Z, Qt::ControlModifier);
    findings.expect_text(scene.lists(), before, "one undo of " + what);
    findings.expect(scene.editor()->toPlainText() == text, "one undo of " + what + " leaves other text");
  };

  scene.select(16, 16);  // "Th|ree"
  scene.press(Qt::Key_Return);
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/Plain/Th/|ree/Four"), "the text after Return in the item");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0 number:0"),
                       "the lists after Return in the item");
  undone("Return in the item");
  scene.press(Qt::Key_Y, Qt::ControlModifier);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0 number:0"), "its redo");
  // Backspace twice takes the new item out of the list and joins it again.
  scene.select(17, 17);
  scene.press(Qt::Key_Backspace);
  scene.press(Qt::Key_Backspace);
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/Plain/Th|ree/Four"), "the text of the joined items");
  findings.expect_text(scene.lists(), before, "the lists of the joined items");

  scene.select(19, 19);  // behind "Three"
  const auto font = scene.editor()->currentCharFormat().font();
  scene.press(Qt::Key_Return);
  findings.expect(scene.editor()->currentCharFormat().font() == font, "the new item lost the font");
  scene.type(QStringLiteral("New"));
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/Plain/Three/New|/Four"), "the text after Return behind it");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0 number:0"),
                       "the lists after Return behind it");
  scene.press(Qt::Key_Z, Qt::ControlModifier);
  undone("Return behind the item");

  // In front of it: the item above is the empty one now, and it has the number.
  scene.select(14, 14);
  scene.press(Qt::Key_Return);
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/Plain//|Three/Four"), "the text after Return in front of it");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0 number:0"),
                       "the lists after Return in front of it");
  undone("Return in front of the item");

  // Out of the list its number is gone, and so it is when its paragraph joins one above.
  scene.select(14, 14);
  scene.press(Qt::Key_Backspace);
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - - number:0"), "Backspace at its start");
  undone("Backspace at its start");
  scene.select(6, 16);  // "Tw|o" to "Th|ree"
  scene.press(Qt::Key_Delete);
  findings.expect_text(scene.shown(), QStringLiteral("One/Tw|ree/Four"), "the text without its first letters");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 number:0"), "the lists without its first letters");
  undone("the deletion");
  scene.select(19, 19);
  scene.press(Qt::Key_Delete);
  findings.expect_text(scene.shown(), QStringLiteral("One/Two/Plain/Three|Four"), "the text after Delete behind it");
  findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3"), "the lists after Delete behind it");
  undone("Delete behind the item");

  // Line breaks that are pasted or committed by an input method, at the caret and over a selection.
  const Typing typing{scene};
  for (const int end : {16, 18}) {
    for (const bool pasted : {true, false}) {
      const auto what = std::string(pasted ? "pasted" : "composed") + (end == 16 ? " lines" : " lines over letters");
      scene.select(16, end);
      if (pasted) {
        typing.paste(QStringLiteral("x\ny\nz"));
      } else {
        typing.compose(QString(), QStringLiteral("x\ny\nz"));
      }
      scene.settle();
      findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0 number:0 number:0"), what);
      undone(what);
    }
  }
  scene.commit();
  findings.expect_text(scene.stored_lists(), before, "the layer's lists");

  // Find and Replace puts line breaks in the same way.
  QTextDocument document;
  document.setPlainText(QStringLiteral("a-b-c\nd-e"));
  QTextCursor cursor(&document);
  auto format = cursor.blockFormat();
  patchy::ui::set_text_list_of_block(format, TextList{TextListStyle::Number, 0, 7});
  cursor.setBlockFormat(format);
  (void)patchy::ui::replace_text_matches(document, QStringLiteral("-"), QStringLiteral("\n"), {});
  QStringList replaced;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    replaced << Scene::text_of(patchy::ui::text_list_of_block(block.blockFormat()));
  }
  findings.expect_text(replaced.join(QLatin1Char(' ')), QStringLiteral("number:0@7 number:0 number:0 - -"),
                       "the lists after Find and Replace");

  // A level up takes the number along.
  Scene deeper(QStringLiteral("One\nTwo"), {{"list:number:0"}, {"list:number:1,liststart:4"}});
  deeper.open();
  deeper.select(4, 4);
  deeper.press(Qt::Key_Backspace);
  findings.expect_text(deeper.lists(), QStringLiteral("number:0 number:0@4"), "one level up");
  deeper.press(Qt::Key_Backspace);
  findings.expect_text(deeper.lists(), QStringLiteral("number:0 -"), "out of the list");
  findings.finish();
}

// The Start number row: what it shows is what it would change, the first numbered item under edit, and the
// button takes the numbers off every item there.
void ui_text_list_start_number_in_the_panel() {
  Findings findings;
  Scene scene(QStringLiteral("One\nTwo\nPlain\nThree\nFour\nDot"),
              {{"list:number:0"}, {"list:number:0"}, {"-"}, {"list:number:0"}, {"list:number:0"}, {"list:bullet:0"}});
  scene.open();
  scene.select(14, 14);
  scene.with_panel([&](QDialog& dialog) {
    const Panel panel(dialog);
    const auto automatic = panel.start->specialValueText();
    findings.expect_text(panel.start_shown(), automatic, "the row at an item that is counted");
    panel.type_start(QStringLiteral("3"));
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0 bullet:0"), "3 typed");
    findings.expect_text(panel.start_shown(), QStringLiteral("3 +"), "the row after it");
    save_widget_artifact("text_list_start_number_panel", dialog);
    save_widget_artifact("text_list_start_number_session", *scene.canvas);
    scene.press(Qt::Key_Z, Qt::ControlModifier);
    findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0 number:0 bullet:0"), "one undo");
    scene.select(14, 14);
    findings.expect_text(panel.start_shown(), automatic, "the row after Undo");
    panel.start->setValue(3);
    scene.settle();

    // Nothing to number in a plain paragraph or at a bullet, and the next item says nothing of this one.
    scene.select(9, 9);
    findings.expect_text(panel.start_shown(), QStringLiteral("off"), "the row in a plain paragraph");
    scene.select(26, 26);
    findings.expect_text(panel.start_shown(), QStringLiteral("off"), "the row at a bullet");
    scene.select(21, 21);
    findings.expect_text(panel.start_shown(), automatic, "the row at the next item");

    // Several paragraphs: the first numbered one, from a plain one on too.
    scene.select(9, 26);
    findings.expect_text(panel.start_shown(), QStringLiteral("3 +"), "the row with several paragraphs");
    panel.type_start(QStringLiteral("12"));
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("number:0 number:0 - number:0@12 number:0 bullet:0"),
                         "12 typed for several");
    scene.select(0, 28);
    findings.expect_text(panel.start_shown(), automatic + QStringLiteral(" +"), "the row with all paragraphs");
    panel.type_start(QStringLiteral("5"));
    scene.settle();
    findings.expect_text(scene.lists(), QStringLiteral("number:0@5 number:0 - number:0@12 number:0 bullet:0"),
                         "5 typed for all");

    // A style keeps the number, and so does a level; a bullet has none, and it does not come back.
    panel.pick(TextListStyle::UpperRoman);
    scene.settle();
    findings.expect_text(scene.lists(),
                         QStringLiteral("upperRoman:0@5 upperRoman:0 upperRoman:0 upperRoman:0@12 upperRoman:0 upperRoman:0"),
                         "another style");
    panel.level->setValue(2);
    scene.settle();
    findings.expect(scene.lists().startsWith(QStringLiteral("upperRoman:1@5 upperRoman:1 ")), "another level");
    scene.select(0, 0);
    panel.pick(TextListStyle::Bullet);
    scene.settle();
    findings.expect_text(panel.start_shown(), QStringLiteral("off"), "the row at a new bullet");
    panel.pick(TextListStyle::Number);
    scene.settle();
    findings.expect_text(panel.start_shown(), automatic, "the row at a number again");
    panel.type_start(QStringLiteral("2"));
    scene.select(0, 28);
    panel.automatic->click();
    scene.settle();
    findings.expect(!scene.lists().contains(QLatin1Char('@')), "the button leaves " + scene.lists().toStdString());
    findings.expect_text(panel.start_shown(), automatic, "the row after the button");
    scene.press(Qt::Key_Z, Qt::ControlModifier);
    findings.expect(scene.lists().count(QLatin1Char('@')) == 2, "one undo of the button leaves " + scene.lists().toStdString());

    // 0 is the way back as well, and the field takes no minus sign.
    scene.select(0, 0);
    findings.expect(scene.lists().startsWith(QStringLiteral("number:1@2 ")), "the first item is " + scene.lists().toStdString());
    panel.type_start(QStringLiteral("0"));
    findings.expect(scene.lists().startsWith(QStringLiteral("number:1 ")), "0 typed leaves " + scene.lists().toStdString());
    panel.type_start(QStringLiteral("-4"));
    findings.expect(scene.lists().startsWith(QStringLiteral("number:1@4 ")), "-4 typed gives " + scene.lists().toStdString());
  });
  findings.finish();
}

// Without a session: the first numbered item of every selected layer, in one undo step, also the same number
// typed again when another layer has a different one.
void ui_text_list_start_number_of_selected_layers() {
  Findings findings;
  Scene scene(QStringLiteral("Head\nOne\nTwo"), {{"-"}, {"list:number:0,liststart:4"}, {"list:number:0"}});
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.addTextLayer('Three\\nFour', {font: 'Carlito',"
                                                " size: 30, x: 60, y: 260, paragraph: {list: 'number'}}).name = 'Other';")));
  MainWindowTestAccess::select_layers(scene.window, {scene.layer().id(), scene.layer("Other").id()}, scene.layer().id());
  scene.settle();
  const auto depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
  scene.with_panel([&](QDialog& dialog) {
    const Panel panel(dialog);
    findings.expect_text(panel.start_shown(), QStringLiteral("4 +"), "the row");
    panel.type_start(QStringLiteral("4"));
    scene.settle();
  });
  findings.expect_text(scene.stored_lists(), QStringLiteral("- number:0@4 number:0"), "the first layer");
  findings.expect_text(scene.stored_lists("Other"), QStringLiteral("number:0@4 number:0"), "the other layer");
  findings.expect(MainWindowTestAccess::active_session_undo_depth(scene.window) == depth + 1U, "not one undo step");
  scene.with_panel([&](QDialog& dialog) {
    Panel(dialog).automatic->click();
    scene.settle();
  });
  findings.expect_text(scene.stored_lists(), QStringLiteral("- number:0 number:0"), "the first layer after Automatic");
  findings.expect_text(scene.stored_lists("Other"), QStringLiteral("number:0 number:0"), "the other layer after it");
  findings.finish();
}

// Every kind of text draws the number and counts on from it, and so do a saved file, a PDF and a shape.
void ui_text_list_start_number_is_drawn_and_saved() {
  register_carlito();
  Findings findings;
  const auto text = QStringLiteral("One\nTwo\nPlain\nThree\nFour\nDeep\nFive");
  const std::vector<Paragraph> paragraphs = {{"list:number:0"}, {"list:number:0"}, {"-"}, {"list:number:0,liststart:3"},
                                             {"list:number:0"}, {"list:number:1,liststart:3"}, {"list:number:0"}};
  for (const auto& kind : {Kind{"point"}, Kind{"box", true}, Kind{"Photoshop box", true, true},
                           Kind{"vertical", false, false, true}, Kind{"path", false, false, false, {}, true}}) {
    const auto plan = plan_of(settings_of(kind, text, 40), stored_paragraphs(text, paragraphs));
    QStringList markers;
    for (auto block = plan.built.document->begin(); block.isValid(); block = block.next()) {
      markers << patchy::ui::list_marker_text(block);
    }
    findings.expect_text(markers.join(QLatin1Char(' ')), QStringLiteral("1. 2.  3. 4. C. 5."), kind.name);
  }

  Scene scene(QStringLiteral("One\nTwo\nPlain\nThree\nFour"),
              {{"list:number:0"}, {"list:number:0"}, {"-"}, {"list:number:0,liststart:3"}, {"list:number:0"}});
  const auto path_of = [](const char* name) {
    return QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QLatin1String(name));
  };
  const auto psd_path = path_of("text_list_start.psd");
  const auto pdf_path = path_of("text_list_start.pdf");
  ensure_artifact_dir();
  const auto clean_up = qScopeGuard([&] {
    QFile::remove(psd_path);
    QFile::remove(pdf_path);
  });
  const auto ink = ink_rect(scene.layer());
  CHECK(run_script(scene.window,
                   QStringLiteral("const d = app.activeDocument;\n"
                                  "if (!d.saveAs('%1')) throw new Error('psd');\n"
                                  "if (!d.exportAs('%2', {editableLayers: true})) throw new Error('pdf');\n"
                                  "const o = app.open('%1');\n"
                                  "const t = o.layers.find(l => l.name === 'Title');\n"
                                  "o.activeLayer = t; t.rerenderText();")
                       .arg(psd_path, pdf_path)));
  scene.settle();
  findings.expect_text(scene.stored_lists(), QStringLiteral("number:0 number:0 - number:0@3 number:0"), "the reopened lists");
  const auto again = ink_rect(scene.layer());
  findings.expect(std::abs(again.left() - ink.left()) <= 1 && std::abs(again.right() - ink.right()) <= 1 &&
                      std::abs(again.top() - ink.top()) <= 1 && std::abs(again.bottom() - ink.bottom()) <= 1,
                  "the reopened layer is drawn elsewhere");
#if defined(PATCHY_HAVE_QT_PDF)
  QPdfDocument reader;
  CHECK(reader.load(pdf_path) == QPdfDocument::Error::None);
  findings.expect_text(reader.getAllText(0).text().simplified(), QStringLiteral("1. One 2. Two Plain 3. Three 4. Four"),
                       "the PDF's text");
  reader.close();
#endif
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.activeLayer.convertToShape();")));
  scene.settle();
  findings.expect(!patchy::layer_is_text(scene.layer()), "Convert to Shape left a text layer");
  const auto shape = ink_rect(scene.layer());
  findings.expect(std::abs(shape.left() - again.left()) <= 1 && std::abs(shape.right() - again.right()) <= 1 &&
                      std::abs(shape.top() - again.top()) <= 1 && std::abs(shape.bottom() - again.bottom()) <= 1,
                  "the shape is not where the text was");
  findings.finish();
}

void ui_script_text_paragraph_list_start() {
  Scene scene(QStringLiteral("Head\nOne\nTwo"), {{"-"}});
  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    const d = app.activeDocument;
    const t = d.activeLayer;
    const show = l => l.textParagraph.list + ':' + l.textParagraph.listStart;
    console.log('plain=' + show(t));
    t.textParagraph = {listStart: 3};
    console.log('no-list=' + show(t));
    t.textParagraph = {list: 'number', listStart: 3};
    console.log('set=' + show(t));
    t.textParagraph = {list: 'upperAlpha', listLevel: 1};
    console.log('style=' + show(t));
    t.textParagraph = {listStart: 9999};
    console.log('largest=' + show(t));
    for (const bad of [-1, 2.5, 10000, '3', NaN]) {
      try { t.textParagraph = {listStart: bad}; console.log('accepted ' + bad); }
      catch (e) { console.log('refused ' + bad); }
    }
    console.log('after=' + show(t));
    t.textParagraph = {listStart: 0};
    console.log('off=' + show(t));
    t.textParagraph = {listStart: 6};
    t.textParagraph = {list: 'bullet'};
    console.log('bullet=' + show(t));
    const made = d.addTextLayer('A\nB', {font: 'Carlito', size: 30, x: 60, y: 250, paragraph: {list: 'number', listStart: 7}});
    made.name = 'Made';
    console.log('made=' + show(made));
    made.text = 'A\nB\nC';
    console.log('longer=' + show(made));
    const marks = d.addTextLayer('A\nB', {font: 'Carlito', size: 30, x: 400, y: 250, paragraph: {list: 'number', listStart: 7}});
    marks.text = 'A\nB\nC';
    marks.name = 'Marks';
    made.text = 'D';
    console.log('shorter=' + show(made));
  )JS")));
  for (const auto* line : {"plain=none:0", "no-list=none:0", "set=number:3", "style=upperAlpha:3", "largest=upperAlpha:9999",
                           "refused -1", "refused 2.5", "refused 10000", "refused 3", "refused NaN", "after=upperAlpha:9999",
                           "off=upperAlpha:0", "bullet=bullet:0", "made=number:7", "longer=number:7", "shorter=number:7"}) {
    if (!backlog_contains(scene.window, QLatin1String(line))) {
      std::printf("  missing: %s\n", line);
      CHECK(false);
    }
  }
  CHECK(scene.stored_lists("Made") == QStringLiteral("number:0@7"));
  CHECK(scene.stored_lists("Marks") == QStringLiteral("number:0@7 number:0 number:0"));
}

void ui_script_text_paragraph_lists() {
  Scene scene(QStringLiteral("One\nTwo"), {{"-"}});
  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    const d = app.activeDocument;
    const show = l => l.textParagraph.list + ':' + l.textParagraph.listLevel;
    const t = d.activeLayer;
    console.log('plain=' + show(t));
    const width = t.bounds.width;
    t.textParagraph = {list: 'bullet', listLevel: 1};
    console.log('set=' + show(t) + ' wider=' + (t.bounds.width > width + 30) + ' text=' + JSON.stringify(t.text));
    t.textParagraph = {list: 'number001'};
    console.log('style=' + show(t));
    t.textParagraph = {spaceAfter: 4};
    console.log('kept=' + show(t));
    const made = d.addTextLayer('A\nB', {font: 'Carlito', size: 30, x: 60, y: 250, paragraph: {list: 'upperRoman'}});
    made.name = 'Made';
    console.log('made=' + show(made));
    made.text = 'A\nB\nC';
    console.log('longer=' + show(made));
    made.text = 'A\u2028x\nB';
    console.log('break=' + made.text.charCodeAt(1) + ' ' + show(made));
    const broken = d.addTextLayer('A\u2028x\nB', {font: 'Carlito', size: 30, x: 400, y: 250, paragraph: {list: 'number'}});
    console.log('made-break=' + broken.text.charCodeAt(1) + ' ' + show(broken));
    broken.textParagraph = {list: 'none'};
    console.log('plain-break=' + broken.text.charCodeAt(1) + ' ' + show(broken));
    t.textParagraph = {list: 'none'};
    console.log('off=' + show(t) + ' as-before=' + (t.bounds.width === width));
    for (const bad of [{list: 'Bullets'}, {list: 3}, {listLevel: 9}, {listLevel: 1.5}, {listLevel: '1'}]) {
      try { made.textParagraph = bad; console.log('accepted ' + JSON.stringify(bad)); }
      catch (e) { console.log('refused ' + JSON.stringify(bad)); }
    }
    console.log('after=' + show(made));
  )JS")));
  for (const auto* line : {"plain=none:0", "set=bullet:1 wider=true text=\"One\\nTwo\"", "style=number001:1",
                           "kept=number001:1", "made=upperRoman:0", "longer=upperRoman:0", "break=8232 upperRoman:0",
                           "made-break=8232 number:0", "plain-break=10 none:0", "off=none:0 as-before=true",
                           "refused {\"list\":\"Bullets\"}", "refused {\"list\":3}", "refused {\"listLevel\":9}",
                           "refused {\"listLevel\":1.5}", "refused {\"listLevel\":\"1\"}", "after=upperRoman:0"}) {
    if (!backlog_contains(scene.window, QLatin1String(line))) {
      std::printf("  missing: %s\n", line);
      CHECK(false);
    }
  }
}

// A saved list opens again as one, and looks the same when it is drawn again. A PDF and Convert to Shape
// keep the markers as what the rest of the text becomes.
void ui_text_list_markers_stay_in_what_is_saved_and_converted() {
  Findings findings;
  Scene scene(QStringLiteral("One\nTwo\nPlain\nOnce more"),
              {{"list:number:0"}, {"list:lowerAlpha:1"}, {"-"}, {"list:number:0"}});
  const auto psd_path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("text_list_saved.psd"));
  const auto pdf_path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("text_list_saved.pdf"));
  ensure_artifact_dir();
  const auto clean_up = qScopeGuard([&] {
    QFile::remove(psd_path);
    QFile::remove(pdf_path);
  });
  const auto before = scene.layer().bounds();
  CHECK(run_script(scene.window,
                   QStringLiteral("const d = app.activeDocument;\n"
                                  "if (!d.saveAs('%1')) throw new Error('psd');\n"
                                  "if (!d.exportAs('%2', {editableLayers: true})) throw new Error('pdf');\n"
                                  "const o = app.open('%1');\n"
                                  "const t = o.layers.find(l => l.name === 'Title');\n"
                                  "o.activeLayer = t; t.rerenderText();")
                       .arg(psd_path, pdf_path)));
  scene.settle();
  findings.expect_text(scene.stored_lists(), QStringLiteral("number:0 lowerAlpha:1 - number:0"), "the reopened lists");
  findings.expect_text(QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText)),
                       QStringLiteral("One\nTwo\nPlain\nOnce more"), "the reopened text");
  const auto again = scene.layer().bounds();
  const auto text_ink = ink_rect(scene.layer());
  findings.expect(std::abs(again.x - before.x) <= 1 && std::abs(again.y - before.y) <= 1 &&
                      std::abs(again.width - before.width) <= 1 && std::abs(again.height - before.height) <= 1,
                  "the reopened layer is drawn at " + std::to_string(again.x) + ", " + std::to_string(again.y) + ", " +
                      std::to_string(again.width) + " x " + std::to_string(again.height) + ", not " +
                      std::to_string(before.x) + ", " + std::to_string(before.y) + ", " + std::to_string(before.width) +
                      " x " + std::to_string(before.height));
#if defined(PATCHY_HAVE_QT_PDF)
  QPdfDocument reader;
  CHECK(reader.load(pdf_path) == QPdfDocument::Error::None);
  findings.expect_text(reader.getAllText(0).text().simplified(), QStringLiteral("1. One 1. Two Plain 1. Once more"),
                       "the PDF's text");
  reader.close();
#endif

  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.activeLayer.convertToShape();")));
  scene.settle();
  const auto& shape = scene.layer();
  findings.expect(!patchy::layer_is_text(shape), "Convert to Shape left a text layer");
  const auto shape_ink = ink_rect(shape);
  findings.expect(std::abs(shape_ink.left() - text_ink.left()) <= 1 && std::abs(shape_ink.right() - text_ink.right()) <= 1 &&
                      std::abs(shape_ink.top() - text_ink.top()) <= 1 &&
                      std::abs(shape_ink.bottom() - text_ink.bottom()) <= 1,
                  "the shape goes from " + std::to_string(shape_ink.left()) + " to " + std::to_string(shape_ink.right()) +
                      ", the text from " + std::to_string(text_ink.left()) + " to " + std::to_string(text_ink.right()));
  findings.finish();
}

}  // namespace

std::vector<patchy::test::TestCase> text_list_tests() {
  return {
      {"ui_text_list_lines_hang_beside_their_markers", ui_text_list_lines_hang_beside_their_markers},
      {"ui_text_list_markers_are_drawn_in_every_kind_of_text", ui_text_list_markers_are_drawn_in_every_kind_of_text},
      {"ui_text_list_keys_add_and_end_items", ui_text_list_keys_add_and_end_items},
      {"ui_text_list_session_shows_markers_and_takes_clicks_on_them",
       ui_text_list_session_shows_markers_and_takes_clicks_on_them},
      {"ui_text_list_line_break_stays_inside_its_item", ui_text_list_line_break_stays_inside_its_item},
      {"ui_text_list_line_keys_follow_the_drawn_lines", ui_text_list_line_keys_follow_the_drawn_lines},
      {"ui_text_list_panel_sets_the_touched_paragraphs", ui_text_list_panel_sets_the_touched_paragraphs},
      {"ui_text_list_panel_sets_selected_layers", ui_text_list_panel_sets_selected_layers},
      {"ui_text_list_starts_from_a_typed_mark", ui_text_list_starts_from_a_typed_mark},
      {"ui_text_list_undo_brings_the_typed_mark_back", ui_text_list_undo_brings_the_typed_mark_back},
      {"ui_text_list_starts_from_typed_letters_only", ui_text_list_starts_from_typed_letters_only},
      {"ui_text_list_starts_while_typing_in_every_kind_of_text",
       ui_text_list_starts_while_typing_in_every_kind_of_text},
      {"ui_text_list_typing_preference", ui_text_list_typing_preference},
      {"ui_text_list_start_number_stays_with_its_item", ui_text_list_start_number_stays_with_its_item},
      {"ui_text_list_start_number_in_the_panel", ui_text_list_start_number_in_the_panel},
      {"ui_text_list_start_number_of_selected_layers", ui_text_list_start_number_of_selected_layers},
      {"ui_text_list_start_number_is_drawn_and_saved", ui_text_list_start_number_is_drawn_and_saved},
      {"ui_script_text_paragraph_list_start", ui_script_text_paragraph_list_start},
      {"ui_script_text_paragraph_lists", ui_script_text_paragraph_lists},
      {"ui_text_list_markers_stay_in_what_is_saved_and_converted",
       ui_text_list_markers_stay_in_what_is_saved_and_converted},
  };
}
