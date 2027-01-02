// "Fit lines to width" (GitHub issue 896, docs/text-fit-lines.md): every line of a text box as wide as the box.
// What is drawn is measured from the pixels; the typing, box, panel, menu and script sides of the setting, and
// the PSD it comes back from.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_fit_lines.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/main_window.hpp"
#include "ui/script_engine.hpp"
#include "ui/text_document.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QStatusBar>
#include <QTest>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::TextFitLines;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

// How far the letters' edges may be from the sides of the box, in whole pixels of the drawn layer: a pixel the
// edge only touches counts or not.
constexpr int kEdge = 1;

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

void register_fonts() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    for (const auto* face : {"Regular", "Bold"}) {
      CHECK(QFontDatabase::addApplicationFont(
                QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/carlito/Carlito-%1.ttf").arg(QLatin1String(face))) >=
            0);
    }
    return true;
  }();
  (void)registered;
}

// The lines a layer shows, top to bottom, in document pixels: rows with ink between rows without. Capitals
// have nothing under their baseline, so any gap between two lines parts them.
std::vector<QRect> ink_lines(const patchy::Layer& layer) {
  const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
  std::vector<QRect> lines;
  QRect line;
  for (int y = 0; y <= image.height(); ++y) {
    QRect row;
    for (int x = 0; y < image.height() && x < image.width(); ++x) {
      if (qAlpha(image.pixel(x, y)) > 60) {
        row |= QRect(x, y, 1, 1);
      }
    }
    if (!row.isNull()) {
      line |= row;
    } else if (!line.isNull()) {
      lines.push_back(line.translated(layer.bounds().x, layer.bounds().y));
      line = QRect();
    }
  }
  return lines;
}

// The widest column without ink inside a line: the space between its words.
int widest_gap(const patchy::Layer& layer, const QRect& line) {
  const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
  int widest = 0;
  int gap = 0;
  for (int x = line.left() - layer.bounds().x; x <= line.right() - layer.bounds().x; ++x) {
    bool ink = false;
    for (int y = line.top() - layer.bounds().y; !ink && y <= line.bottom() - layer.bounds().y; ++y) {
      ink = qAlpha(image.pixel(x, y)) > 60;
    }
    gap = ink ? 0 : gap + 1;
    widest = std::max(widest, gap);
  }
  return widest;
}

std::string described(const std::vector<QRect>& lines) {
  std::string out;
  for (const auto& line : lines) {
    out += " [" + std::to_string(line.left()) + ".." + std::to_string(line.right()) + " x " + std::to_string(line.top()) +
           ".." + std::to_string(line.bottom()) + "]";
  }
  return out;
}

// One document at 100% with one text layer, "Poster", from a script.
struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};

  explicit Scene(const QString& make_poster) {
    register_fonts();
    show_window(window);
    window.resize(1400, 1000);
    choose_text_anti_alias(window, patchy::kTextAntiAliasSmooth);  // an earlier test may have left Strong
    CHECK(run_script(window, QStringLiteral("const d = app.newDocument(900, 760, {name: 'Fit'});\n"
                                            "const poster = %1;\nposter.name = 'Poster';")
                                 .arg(make_poster)));
    document().print_settings().horizontal_ppi = 72.0;
    document().print_settings().vertical_ppi = 72.0;
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    document().set_active_layer(layer().id());
    MainWindowTestAccess::mark_active_session_saved(window);
    require_action(window, "toolTypeAction")->trigger();
    settle();
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer(const char* name = "Poster") {
    const auto* found = layer_named(std::as_const(document()), name);
    CHECK(found != nullptr);
    return *found;
  }
  [[nodiscard]] std::vector<QRect> lines(const char* name = "Poster") { return ink_lines(layer(name)); }
  [[nodiscard]] std::optional<TextFitLines> setting(const char* name = "Poster") {
    return patchy::text_fit_lines_for_layer(layer(name));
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
  void script(const QString& source) {
    CHECK(run_script(window, QStringLiteral("const poster = app.activeDocument.layers.find(l => l.name === 'Poster');\n") +
                                 source));
    settle();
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

  // The largest size in each paragraph of the session, in document pixels.
  [[nodiscard]] std::vector<double> session_sizes() const {
    std::vector<double> sizes;
    for (auto block = editor()->document()->begin(); block.isValid(); block = block.next()) {
      double largest = 0.0;
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        largest = std::max(largest, patchy::ui::character_format_size_basis(it.fragment().charFormat()));
      }
      sizes.push_back(largest / canvas->zoom());
    }
    return sizes;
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
  void drag_handle(const char* name, QPoint by) {
    auto* handle = canvas->findChild<QWidget*>(QLatin1String(name), Qt::FindDirectChildrenOnly);
    CHECK(handle != nullptr && handle->isVisible());
    if (handle == nullptr) {
      return;
    }
    editor()->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    const auto from = handle->geometry().center();
    drag(*canvas, from, from + by);
    settle();
  }
  [[nodiscard]] QRect session_box() const {
    const auto number = [this](const char* name) { return editor()->property(name).toInt(); };
    return QRect(number("patchy.documentTextX"), number("patchy.documentTextY"), number("patchy.documentTextWidth"),
                 number("patchy.documentTextHeight"));
  }

  // Runs `body` in the open Character panel.
  void with_panel(const std::function<void(QDialog&)>& body) {
    auto* button = window.findChild<QPushButton*>(QStringLiteral("textCharacterButton"));
    CHECK(button != nullptr);
    if (button == nullptr) {
      return;
    }
    bool ran = false;
    QTimer::singleShot(0, guarded([this, &body, &ran] {
      auto* dialog = window.findChild<QDialog*>(QStringLiteral("textCharacterDialog"));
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

QString poster(const QString& text, const QString& options) {
  return QStringLiteral("d.addTextLayer('%1', {font: 'Carlito', size: 40, x: 60, y: 40, color: '#1040c0'%2})")
      .arg(QString(text).replace(QLatin1Char('\n'), QStringLiteral("\\n")), options);
}

const auto kThreeLines = QStringLiteral("ONE\nA LONGER LINE\nTHE LONGEST LINE OF THEM ALL");
const auto kInBox = QStringLiteral(", box: {width: 400, height: 200}, fitLines: true");

void expect_lines_fill(Findings& findings, const std::vector<QRect>& lines, std::size_t count, int left, int width,
                       const std::string& what) {
  findings.expect(lines.size() == count, what + " shows " + std::to_string(lines.size()) + " lines:" + described(lines));
  for (std::size_t index = 0; index < lines.size(); ++index) {
    const auto name = what + ", line " + std::to_string(index + 1U) + ":";
    findings.expect_near(lines[index].left(), left, kEdge, name + " the left edge");
    findings.expect_near(lines[index].right() + 1, left + width, kEdge, name + " the right edge");
  }
}

void ui_text_fit_lines_are_as_wide_as_the_box() {
  Findings findings;
  Scene scene(poster(kThreeLines, kInBox));
  auto lines = scene.lines();
  expect_lines_fill(findings, lines, 3U, 60, 400, "the poster");
  if (lines.size() == 3U) {
    // The same gap between all lines: a quarter of their average height.
    const double average = (lines[0].height() + lines[1].height() + lines[2].height()) / 3.0;
    for (const std::size_t index : {0U, 1U}) {
      findings.expect_near(lines[index + 1U].top() - lines[index].bottom() - 1, 0.25 * average, 3.0,
                           "the gap under line " + std::to_string(index + 1U));
    }
  }
  const auto box = MainWindowTestAccess::document(scene.window).layers().back().metadata();
  findings.expect_text(QString::fromStdString(box.at(patchy::kLayerMetadataTextBoxWidth)), QStringLiteral("400"), "the width");
  findings.expect(!lines.empty() && std::abs(std::stoi(box.at(patchy::kLayerMetadataTextBoxHeight)) -
                                             (lines.back().bottom() + 1 - 40)) < lines.back().height(),
                  "the box is " + box.at(patchy::kLayerMetadataTextBoxHeight) + " px high for" + described(lines));
  for (const auto* align : {"center", "right", "justify", "left"}) {
    scene.script(QStringLiteral("poster.textAlign = '%1';").arg(QLatin1String(align)));
    expect_lines_fill(findings, scene.lines(), 3U, 60, 400, std::string("aligned ") + align);
  }

  // A line of several sizes, weights and colors is scaled as a whole.
  scene.script(QStringLiteral("poster.setTextRuns([{text: 'BIG ', size: 80, bold: true, color: '#c02020'},"
                              " {text: 'SMALL', size: 20}, {text: '\\nTRACKED OUT', size: 20}]);"));
  expect_lines_fill(findings, scene.lines(), 2U, 60, 400, "the mixed line");
  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    const runs = app.activeDocument.activeLayer.textRuns.filter(r => r.text.trim());
    console.log('ratio=' + (runs[0].size / runs[1].size).toFixed(2) + ' ' + runs[0].bold + runs[1].bold + ' ' + runs[0].color);
  )JS")));
  findings.expect(backlog_contains(scene.window, QStringLiteral("ratio=4.00 truefalse #c02020")), "the mixed line's runs");
  findings.finish();
}

// Lines that cannot be as wide as the box, or have nothing to measure.
void ui_text_fit_lines_keep_short_and_empty_lines_in_bounds() {
  Findings findings;
  Scene scene(poster(QStringLiteral("I\n-\n\n   \nWIDE ENOUGH"), QStringLiteral(", box: {width: 240, height: 200}, fitLines: true")));
  const auto lines = scene.lines();
  findings.expect(lines.size() == 3U, "the lines are" + described(lines));
  if (lines.size() == 3U) {
    // One letter is no larger than the box is wide, and punctuation a quarter of that.
    findings.expect(lines[0].width() < 120 && lines[0].height() > 130 && lines[0].height() < 180,
                    "the letter is" + described({lines[0]}));
    findings.expect(lines[1].width() < 40, "the dash is" + described({lines[1]}));
    findings.expect_near(lines[2].width(), 240, kEdge, "the words' width");
    findings.expect(lines[2].top() - lines[1].bottom() > lines[2].height(), "the empty lines take no room:" + described(lines));
  }
  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    const t = app.activeDocument.activeLayer;
    console.log('text=' + JSON.stringify(t.text));
    console.log('sizes=' + t.textRuns.filter(r => r.text.trim()).map(r => Math.round(r.size)).slice(0, 2).join(','));
    t.text = ''; 
    console.log('empty=' + JSON.stringify(t.textFitLines));
  )JS")));
  findings.expect(backlog_contains(scene.window, QStringLiteral("text=\"I\\n-\\n\\n   \\nWIDE ENOUGH\"")), "the text changed");
  findings.expect(backlog_contains(scene.window, QStringLiteral("sizes=240,60")), "the largest sizes");
  findings.finish();
}

// Right-to-left, mixed and tracked text, a kerning number, glyph scales and a warp: the line still meets the width.
void ui_text_fit_lines_measure_what_is_drawn() {
  Findings findings;
  Scene scene(poster(QStringLiteral("WAVY\nAVATAR TO GO"), kInBox));
  scene.open();
  // A number for the gap between two letters, as typed in the Character panel.
  scene.with_panel([&](QDialog& dialog) {
    auto* kerning = dialog.findChild<QSpinBox*>(QStringLiteral("textCharacterKerningSpin"));
    auto* tracking = dialog.findChild<QSpinBox*>(QStringLiteral("textCharacterTrackingSpin"));
    auto* wide = dialog.findChild<QSpinBox*>(QStringLiteral("textCharacterHScaleSpin"));
    CHECK(kerning != nullptr && tracking != nullptr && wide != nullptr);
    if (kerning == nullptr || tracking == nullptr || wide == nullptr) {
      return;
    }
    scene.select(1, 1);
    kerning->setValue(300);
    scene.settle();
    scene.select(5, 11);
    tracking->setValue(200);
    scene.settle();
    scene.select(12, 14);
    wide->setValue(150);
    scene.settle();
  });
  const auto kerned = scene.session_sizes();
  scene.commit();
  expect_lines_fill(findings, scene.lines(), 2U, 60, 400, "the kerned and tracked lines");
  CHECK(kerned.size() == 2U);
  scene.open();
  const auto again = scene.session_sizes();
  for (std::size_t index = 0; index < 2U && again.size() == 2U && kerned.size() == 2U; ++index) {
    findings.expect_near(again[index], kerned[index], 0.1, "the size in the next session");
  }
  scene.select(0, 0);
  scene.commit();
  expect_lines_fill(findings, scene.lines(), 2U, 60, 400, "the lines after a look");

  const auto families = QFontDatabase::families(QFontDatabase::Hebrew);
  if (families.contains(QStringLiteral("Arial"))) {
    for (const auto* align : {"left", "center", "right"}) {
      scene.script(QStringLiteral("d = app.activeDocument; d.layers.filter(l => l.name === 'Hebrew').forEach(l => l.remove());\n"
                                  "d.addTextLayer('\u05E9\u05DC\u05D5\u05DD\\n\u05E2\u05D1\u05E8\u05D9\u05EA 2027 ABC\\nEND',"
                                  " {font: 'Arial', size: 30, x: 80, y: 300, box: {width: 300, height: 100}, align: '%1',"
                                  " fitLines: true}).name = 'Hebrew';")
                       .arg(QLatin1String(align))
                       .prepend(QStringLiteral("let d;\n")));
      expect_lines_fill(findings, scene.lines("Hebrew"), 3U, 80, 300, std::string("Hebrew aligned ") + align);
    }
  }
  findings.finish();
}

// Every edit sizes its own line and no other; the caret and a click are where the letters are.
// An emoji is a picture in its own colours, not an outline in the text's, and as wide as its picture is. Qt's
// FreeType engine gives a wrong advance for a large one, which put the next letter over it.
void ui_text_fit_lines_draw_emoji_in_color() {
  const auto fonts = patchy::test::test_font_candidates(patchy::test::TestFontRole::ColorEmoji);
  if (std::none_of(fonts.begin(), fonts.end(), [](const QString& path) { return QFile::exists(path); })) {
    patchy::test::skip(patchy::test::SkipKind::platform, "no emoji font on this machine");
  }
  patchy::test::register_test_fonts(patchy::test::TestFontRole::ColorEmoji);
  Findings findings;
  Scene scene(poster(QString::fromUtf8("HI \xF0\x9F\x98\x80 YOU\n\xF0\x9F\x98\x80\xF0\x9F\x98\x80\n\xF0\x9F\x98\x80"),
                     QStringLiteral(", box: {width: 300, height: 200}, fitLines: true")));
  const auto check = [&](const std::string& what) {
    auto lines = scene.lines();
    if (lines.size() != 3U) {
      findings.expect(false, what + " shows" + described(lines));
      return;
    }
    // No letter gets larger than the box is wide, and a picture is a little smaller than its letter.
    findings.expect(lines[2].width() > 270 && lines[2].width() <= 300, what + ", the lone emoji:" + described({lines[2]}));
    findings.expect_near(static_cast<double>(lines[2].height()) / lines[2].width(), 1.0, 0.05, what + ", its height to its width");
    lines.pop_back();
    expect_lines_fill(findings, lines, 2U, 60, 300, what);
    const auto& layer = scene.layer();
    const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
    QRect picture;
    for (int y = lines[0].top() - layer.bounds().y; y <= lines[0].bottom() - layer.bounds().y; ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const auto pixel = image.pixel(x, y);
        if (qAlpha(pixel) > 200 && qRed(pixel) > 200 && qBlue(pixel) < 120) {
          picture |= QRect(x, y, 1, 1);
        }
      }
    }
    findings.expect(picture.width() > 30, what + ", the emoji's yellow is" + described({picture}));
    int letters = 0;
    for (int y = picture.top(); y <= picture.bottom(); ++y) {
      for (int x = picture.left(); x <= picture.right(); ++x) {
        const auto pixel = image.pixel(x, y);
        letters += qAlpha(pixel) > 200 && qRed(pixel) < 60 && qBlue(pixel) > 160 ? 1 : 0;
      }
    }
    findings.expect(letters == 0, what + ": " + std::to_string(letters) + " pixels of letters over the emoji");
  };
  check("fitted");
  scene.open();
  scene.select(2, 2);
  scene.type(QStringLiteral("GH"));
  scene.commit();
  check("after typing");
  findings.finish();
}

void ui_text_fit_lines_follow_typing() {
  Findings findings;
  Scene scene(poster(kThreeLines, kInBox));
  const auto before = scene.lines();
  scene.open();
  const auto start = scene.session_sizes();
  CHECK(start.size() == 3U);
  const auto depth = scene.editor()->document()->availableUndoSteps();
  findings.expect(depth == 0, "a session starts with " + std::to_string(depth) + " steps to undo");

  const auto canvas_x = [&](double x) {
    return static_cast<double>(scene.canvas->widget_position_for_document_point(QPoint(static_cast<int>(x), 0)).x());
  };
  const auto check_places = [&](const std::string& what) {
    for (const int position : {1, 3, 6, 11, 17, 21, 30, static_cast<int>(scene.editor()->toPlainText().size())}) {
      scene.select(position, position);
      const auto caret = scene.caret();
      findings.expect(caret.height() > 4.0, what + ": no caret at " + std::to_string(position));
      scene.select(0, 0);
      scene.click(caret.center());
      const auto found = scene.editor()->textCursor().position();
      findings.expect(found == position, what + ": a click at the caret of " + std::to_string(position) + " goes to " +
                                             std::to_string(found));
    }
  };
  check_places("before typing");

  scene.select(3, 3);
  // The caret stands behind the room the last letter keeps to its right, which grows with it.
  findings.expect_near(scene.caret().center().x(), canvas_x(460 + 0.04 * start[0]), 0.04 * start[0], "the caret behind the first line");
  const auto tall = scene.caret().height();
  scene.type(QStringLiteral(" MORE"));
  auto sizes = scene.session_sizes();
  CHECK(sizes.size() == 3U);
  findings.expect(sizes[0] < start[0] * 0.7, "the typed line stays large: " + std::to_string(sizes[0]));
  findings.expect_near(sizes[1], start[1], 0.05, "the second line's size");
  findings.expect_near(sizes[2], start[2], 0.05, "the third line's size");
  findings.expect_near(scene.caret().center().x(), canvas_x(460 + 0.04 * sizes[0]), 0.04 * sizes[0] + 1.0,
                       "the caret behind the typed letters");
  findings.expect(scene.caret().height() < tall * 0.75, "the caret keeps its height");
  check_places("after typing");

  // Return makes two lines of one, and Backspace one of two.
  scene.select(3, 3);
  scene.press(Qt::Key_Return);
  sizes = scene.session_sizes();
  findings.expect(sizes.size() == 4U, "Return leaves " + std::to_string(sizes.size()) + " lines");
  findings.expect_near(sizes[0], start[0], 0.3, "the first line's size after Return");
  scene.press(Qt::Key_Backspace);
  sizes = scene.session_sizes();
  findings.expect(sizes.size() == 3U && sizes[0] < start[0] * 0.7, "Backspace does not join the lines");
  const auto joined = scene.editor()->toPlainText();
  findings.expect_text(joined, QStringLiteral("ONE MORE\nA LONGER LINE\nTHE LONGEST LINE OF THEM ALL"), "the joined text");

  // Undo goes all the way back, and Redo all the way forward.
  int undos = 0;
  while (scene.editor()->document()->isUndoAvailable() && undos < 40) {
    scene.press(Qt::Key_Z, Qt::ControlModifier);
    ++undos;
  }
  findings.expect_text(scene.editor()->toPlainText(), kThreeLines, "the text after Undo");
  sizes = scene.session_sizes();
  for (std::size_t index = 0; index < 3U && sizes.size() == 3U; ++index) {
    findings.expect_near(sizes[index], start[index], 0.05, "a size after Undo");
  }
  findings.expect(undos <= 10, "Undo took " + std::to_string(undos) + " steps for seven keys");
  for (int redo = 0; redo < undos; ++redo) {
    scene.press(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  }
  findings.expect_text(scene.editor()->toPlainText(), joined, "the text after Redo");
  scene.commit();
  const auto after = scene.lines();
  expect_lines_fill(findings, after, 3U, 60, 400, "the committed text");
  findings.expect(!after.empty() && !before.empty() && after[0].height() < before[0].height(), "the first line is as tall");

  MainWindowTestAccess::undo(scene.window);
  scene.settle();
  findings.expect(scene.lines() == before, "Undo of the whole edit leaves" + described(scene.lines()));
  findings.finish();
}

// The sides of the box set the width, the lines its height.
void ui_text_fit_lines_follow_the_box() {
  Findings findings;
  Scene scene(poster(kThreeLines, kInBox));
  scene.open();
  const auto start = scene.session_sizes();
  const auto box = scene.session_box();
  findings.expect(box.width() == 400 && box.topLeft() == QPoint(60, 40), "the session's box");
  for (const auto* name : {"textBoxResizeHandleTop", "textBoxResizeHandleBottom", "textBoxResizeBandTop",
                           "textBoxResizeBandBottom"}) {
    const auto* part = scene.canvas->findChild<QWidget*>(QLatin1String(name), Qt::FindDirectChildrenOnly);
    findings.expect(part == nullptr || !part->isVisible(), std::string(name) + " is shown");
  }
  scene.drag_handle("textBoxResizeHandleRight", QPoint(-100, 40));
  auto narrow = scene.session_box();
  findings.expect_near(narrow.width(), 300, 1.0, "the narrower width");
  findings.expect(narrow.topLeft() == box.topLeft(), "the box moved");
  findings.expect_near(narrow.height(), box.height() * 0.75, 4.0, "the narrower box's height");
  auto sizes = scene.session_sizes();
  for (std::size_t index = 0; index < 3U && sizes.size() == 3U; ++index) {
    findings.expect_near(sizes[index] / start[index], narrow.width() / 400.0, 0.01, "a size in the narrower box");
  }
  scene.drag_handle("textBoxResizeHandleRight", QPoint(220, 0));
  const auto wide = scene.session_box();
  findings.expect_near(wide.width(), narrow.width() + 220, 1.0, "the wider width");
  scene.drag_handle("textBoxResizeHandleLeft", QPoint(40, 0));
  const auto moved = scene.session_box();
  findings.expect_near(moved.x(), 100, 1.0, "the left side");
  findings.expect_near(moved.x() + moved.width(), wide.x() + wide.width(), 1.0, "the right side");
  scene.commit();
  expect_lines_fill(findings, scene.lines(), 3U, moved.x(), moved.width(), "the resized box");

  // Free Transform scales the block: the lines are sized for the new width, and the setting stays.
  const auto scaled_setting = [&](const QString& what, double x, double y) {
    require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
    scene.canvas->set_show_transform_controls(true);
    QApplication::processEvents();
    auto* scale_x = scene.window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleXSpin"));
    auto* scale_y = scene.window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"));
    auto* apply = scene.window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
    auto* link = scene.window.findChild<QPushButton*>(QStringLiteral("freeTransformLinkScaleButton"));
    CHECK(scale_x != nullptr && scale_y != nullptr && apply != nullptr && link != nullptr);
    link->setChecked(x == y);
    scale_x->setValue(x);
    scale_y->setValue(y);
    QApplication::processEvents();
    apply->click();
    scene.settle();
    const auto lines = scene.lines();
    findings.expect(lines.size() == 3U, what.toStdString() + " shows" + described(lines));
    for (const auto& line : lines) {
      findings.expect_near(line.width(), lines.front().width(), 2.0, what.toStdString() + ": a line's width");
    }
    findings.expect(scene.setting().has_value() && scene.setting()->on, what.toStdString() + " ends the setting");
    return lines;
  };
  const auto half = scaled_setting(QStringLiteral("half the size"), 50.0, 50.0);
  findings.expect_near(half.front().width(), moved.width() / 2.0, 2.0, "half the width");
  const auto flat = scaled_setting(QStringLiteral("half the height"), 100.0, 50.0);
  findings.expect_near(flat.front().width(), half.front().width(), 2.0, "the width of the flat text");
  findings.expect_near(flat.front().height(), half.front().height() / 2.0, 2.0, "the height of the flat text");
  // And an edit of the stretched text still fits its lines.
  scene.script(QStringLiteral("poster.text = 'OTHER\\nWORDS IN HERE';"));
  const auto other = scene.lines();
  findings.expect(other.size() == 2U, "the stretched text shows" + described(other));
  for (const auto& line : other) {
    findings.expect_near(line.width(), flat.front().width(), 2.0, "the edited stretched line");
  }
  findings.finish();
}

void ui_text_fit_lines_gaps() {
  Findings findings;
  Scene scene(poster(QStringLiteral("TWO WORDS\nAND THREE MORE"), kInBox));
  const auto plain = scene.lines();
  CHECK(plain.size() == 2U);
  const double plain_gap = static_cast<double>(widest_gap(scene.layer(), plain[0])) / plain[0].height();
  scene.script(QStringLiteral("poster.textFitLines = {wordGap: 2.5};"));
  auto lines = scene.lines();
  expect_lines_fill(findings, lines, 2U, 60, 400, "wider spaces");
  findings.expect(lines[0].height() < plain[0].height(), "wider spaces leave the letters as tall");
  const double wide_gap = static_cast<double>(widest_gap(scene.layer(), lines[0])) / lines[0].height();
  findings.expect(wide_gap > plain_gap * 1.8 && wide_gap < plain_gap * 2.6,
                  "the gap goes from " + std::to_string(plain_gap) + " to " + std::to_string(wide_gap) + " of the height");
  scene.script(QStringLiteral("poster.textFitLines = {wordGap: 0};"));
  lines = scene.lines();
  expect_lines_fill(findings, lines, 2U, 60, 400, "no spaces");
  findings.expect(widest_gap(scene.layer(), lines[0]) < lines[0].height() / 5, "there is still a space");
  scene.script(QStringLiteral("poster.textFitLines = {wordGap: 1, lineGap: 1};"));
  lines = scene.lines();
  expect_lines_fill(findings, lines, 2U, 60, 400, "a wide line gap");
  findings.expect(lines[0].height() == plain[0].height(), "the spaces' width does not come back");
  findings.expect_near(lines[1].top() - lines[0].bottom() - 1, (lines[0].height() + lines[1].height()) / 2.0, 4.0,
                       "a line gap of 1");
  scene.script(QStringLiteral("poster.textFitLines = {lineGap: 0};"));
  QRect closed;
  for (const auto& line : scene.lines()) {
    closed |= line;
  }
  findings.expect_near(closed.height(), plain[0].height() + plain[1].height(), 4.0, "the height without a line gap");

  // Letters typed beside a widened space are ordinary letters.
  scene.script(QStringLiteral("poster.textFitLines = {wordGap: 2.5, lineGap: 0.25};"));
  scene.open();
  scene.select(3, 3);
  scene.type(QStringLiteral("X Y"));
  scene.select(0, 0);
  scene.commit();
  expect_lines_fill(findings, scene.lines(), 2U, 60, 400, "letters typed beside a wide space");
  findings.expect_text(QString::fromStdString(scene.layer().metadata().at(patchy::kLayerMetadataText)),
                       QStringLiteral("TWOX Y WORDS\nAND THREE MORE"), "the text");
  scene.script(QStringLiteral("poster.textFitLines = {wordGap: 1};"));
  const auto back = scene.lines();
  scene.script(QStringLiteral("poster.text = 'TWOX Y WORDS\\nAND THREE MORE';"));
  findings.expect(scene.lines() == back, "a wide space left its mark:" + described(back) + " and" + described(scene.lines()));
  findings.finish();
}

// The Character panel and the Type menu, on selected layers and in a session. Off leaves ordinary text with the
// sizes it shows, and each change is one undo step.
void ui_text_fit_lines_panel_and_menu() {
  Findings findings;
  Scene scene(poster(kThreeLines, QString()));
  auto* action = require_action(scene.window, "typeFitLinesAction");
  const auto before = scene.lines();
  const auto all = before[0] | before[1] | before[2];
  const auto depth = [&] { return MainWindowTestAccess::active_session_undo_depth(scene.window); };
  const auto start = depth();
  std::vector<QRect> fitted;
  scene.with_panel([&](QDialog& dialog) {
    auto* fit = dialog.findChild<QCheckBox*>(QStringLiteral("textCharacterFitLines"));
    auto* words = dialog.findChild<QSpinBox*>(QStringLiteral("textCharacterWordGapSpin"));
    auto* gap = dialog.findChild<QSpinBox*>(QStringLiteral("textCharacterLineGapSpin"));
    auto* leading = dialog.findChild<QWidget*>(QStringLiteral("textCharacterLeadingSpin"));
    CHECK(fit != nullptr && words != nullptr && gap != nullptr && leading != nullptr);
    if (fit == nullptr || words == nullptr || gap == nullptr || leading == nullptr) {
      return;
    }
    findings.expect(fit->isEnabled() && !fit->isChecked() && !words->isEnabled() && !gap->isEnabled() && leading->isEnabled(),
                    "the panel before");
    findings.expect(words->value() == 100 && gap->value() == 25, "the panel's gaps before");
    fit->click();
    scene.settle();
    // Point text becomes a box as wide as its widest line, in the same place.
    fitted = scene.lines();
    expect_lines_fill(findings, fitted, 3U, all.left(), all.width(), "point text");
    findings.expect_near(fitted[0].top(), before[0].top(), 2.0, "the top of point text");
    findings.expect(fit->isChecked() && words->isEnabled() && gap->isEnabled() && !leading->isEnabled(), "the panel while on");
    findings.expect(depth() == start + 1U, "the switch is " + std::to_string(depth() - start) + " undo steps");
    save_widget_artifact("text_fit_lines_character_panel", dialog);
    words->setValue(200);
    gap->setValue(50);
    scene.settle();
    findings.expect(scene.setting() == (TextFitLines{true, 2.0, 0.5}), "the gaps do not reach the layer");
    findings.expect(depth() == start + 3U, "the gaps are " + std::to_string(depth() - start - 1U) + " undo steps");
    const auto wide = scene.lines();
    fit->click();
    scene.settle();
    findings.expect(scene.lines() == wide, "turning it off changes the lines:" + described(wide) + " to" + described(scene.lines()));
    findings.expect(!fit->isChecked() && !words->isEnabled() && leading->isEnabled(), "the panel after");
    findings.expect(words->value() == 200 && gap->value() == 50, "the gaps are forgotten");
    findings.expect(depth() == start + 4U, "off is no undo step");
  });
  // Ordinary text: a letter changes nothing but its line's width.
  scene.open();
  const auto sizes = scene.session_sizes();
  scene.select(3, 3);
  scene.type(QStringLiteral("X"));
  findings.expect(scene.session_sizes() == sizes, "text with the setting off is still sized");
  scene.commit();
  MainWindowTestAccess::undo(scene.window);
  for (int step = 0; step < 4; ++step) {
    MainWindowTestAccess::undo(scene.window);
  }
  scene.settle();
  findings.expect(scene.lines() == before, "Undo leaves" + described(scene.lines()));
  findings.expect(!scene.setting().has_value(), "Undo leaves the setting");

  // The menu: selected layers, then the open session, whose Undo takes the whole change back.
  action->trigger();
  scene.settle();
  findings.expect(scene.setting().has_value() && scene.lines() == fitted, "the menu's text is" + described(scene.lines()));
  action->trigger();
  scene.settle();
  findings.expect(scene.setting() == (TextFitLines{false, 1.0, 0.25}), "the menu does not turn it off");
  MainWindowTestAccess::undo(scene.window);
  MainWindowTestAccess::undo(scene.window);
  scene.settle();
  scene.open();
  const auto point_sizes = scene.session_sizes();
  const auto flow = scene.editor()->property("patchy.documentTextFlow").toString();
  action->trigger();
  scene.settle();
  findings.expect(scene.session_sizes() != point_sizes, "the menu does nothing in a session");
  scene.press(Qt::Key_Z, Qt::ControlModifier);
  findings.expect(scene.session_sizes() == point_sizes, "Undo in the session leaves the sizes");
  findings.expect_text(scene.editor()->property("patchy.documentTextFlow").toString(), flow, "the kind of text after Undo");
  scene.press(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  scene.commit();
  findings.expect(scene.lines() == fitted, "Redo in the session leaves" + described(scene.lines()));
  findings.finish();
}

// Where it cannot work it says so and changes nothing, and what would break it is refused too.
void ui_text_fit_lines_refusals() {
  Findings findings;
  Scene scene(poster(kThreeLines, kInBox));
  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    const d = app.activeDocument;
    const poster = d.layers.find(l => l.name === 'Poster');
    const tell = (name, work) => { try { work(); console.log(name + ': done'); } catch (e) { console.log(name + ': ' + e.message); } };
    const o = more => Object.assign({font: 'Carlito', size: 30, x: 500, y: 60}, more);
    const tall = d.addTextLayer('TALL', o({orientation: 'vertical'}));
    const listed = d.addTextLayer('A\nB', o({paragraph: {list: 'bullet'}}));
    tell('tall', () => tall.textFitLines = true);
    tell('listed', () => listed.textFitLines = {wordGap: 1});
    tell('vertical', () => poster.textOrientation = 'vertical');
    tell('list', () => poster.textParagraph = {list: 'number'});
    tell('indent', () => poster.textParagraph = {startIndent: 40, spaceBefore: 6});
    console.log('kept=' + JSON.stringify(poster.textFitLines) + ' ' + poster.textParagraph.list + ' ' + poster.textParagraph.startIndent
                + ' ' + poster.textParagraph.spaceBefore + ' ' + JSON.stringify(listed.textFitLines) + listed.textParagraph.list);
    tell('made', () => d.addTextLayer('TALL', o({orientation: 'vertical', fitLines: true})));
    for (const bad of [3, 'on', [], {wordGap: 3.5}, {lineGap: -0.1}, {width: 8}, {width: '400'}, {gap: 1}])
      tell('bad ' + JSON.stringify(bad), () => poster.textFitLines = bad);
    console.log('still=' + JSON.stringify(poster.textFitLines));
  )JS")));
  for (const auto* line :
       {"tall: Fit Lines to Width needs horizontal text that is not in a shape or on a path.",
        "listed: Fit Lines to Width does not work with bullets or numbering. Remove the list first.",
        "vertical: Set textFitLines to null before making the text vertical.",
        "list: Turn off Fit Lines to Width before adding bullets or numbering.", "indent: done",
        "kept={\"width\":400,\"wordGap\":1,\"lineGap\":0.25} none 0 6 nullbullet",
        "made: fitLines needs horizontal text without a list, an area or a path.",
        "bad 3: textFitLines must be true, false, null or an object with width, wordGap and lineGap.",
        "bad {\"wordGap\":3.5}: textFitLines: wordGap must be a number from 0 to 3.",
        "bad {\"lineGap\":-0.1}: textFitLines: lineGap must be a number from 0 to 2.",
        "bad {\"width\":8}: textFitLines: width must be a number from 16 to 30000.",
        "bad {\"width\":\"400\"}: textFitLines: width must be a number from 16 to 30000.",
        "bad {\"gap\":1}: textFitLines: unknown option gap. It takes width, wordGap and lineGap.",
        "still={\"width\":400,\"wordGap\":1,\"lineGap\":0.25}"}) {
    findings.expect(backlog_contains(scene.window, QLatin1String(line)), std::string("missing: ") + line);
  }
  scene.settle();
  expect_lines_fill(findings, scene.lines(), 3U, 60, 400, "the poster after the refusals");

  // The same from the window, in a session.
  scene.document().set_active_layer(scene.layer().id());
  scene.open();
  require_action(scene.window, "typeOrientationVerticalAction")->trigger();
  scene.settle();
  findings.expect_text(scene.window.statusBar()->currentMessage(),
                       QStringLiteral("Turn off Fit Lines to Width before making the text vertical."), "the message");
  findings.expect(scene.session_sizes().size() == 3U, "the session changed");
  scene.commit();
  expect_lines_fill(findings, scene.lines(), 3U, 60, 400, "the poster after the session");
  findings.finish();
}

// A request with nothing but indents does nothing to fitted lines and is no error; one that also sets the space
// around the paragraphs changes only that.
void ui_text_fit_lines_leave_indents_alone() {
  Findings findings;
  Scene scene(poster(kThreeLines, kInBox));
  const auto lines = scene.lines();
  scene.script(QStringLiteral("poster.textParagraph = {firstLineIndent: 12, startIndent: 40, endIndent: 8};\n"
                              "console.log('indents taken');"));
  findings.expect(backlog_contains(scene.window, QStringLiteral("indents taken")), "the script's indents are an error");
  findings.expect(scene.lines() == lines, "the script's indents move the lines:" + described(scene.lines()));

  scene.document().set_active_layer(scene.layer().id());
  scene.open();
  scene.select(0, static_cast<int>(kThreeLines.size()));
  const auto formats = [&scene] {
    std::vector<QTextBlockFormat> all;
    for (auto block = scene.editor()->document()->begin(); block.isValid(); block = block.next()) {
      all.push_back(block.blockFormat());
    }
    return all;
  };
  const auto changed = [&scene] { return scene.editor()->property("patchy.textEditorChanged").toBool(); };
  // The panel's indent fields are off for fitted lines; a value set in one still sends the request.
  const auto set_in_panel = [&scene](const char* field, double value) {
    auto* button = scene.window.findChild<QPushButton*>(QStringLiteral("textParagraphButton"));
    CHECK(button != nullptr);
    bool ran = false;
    QTimer::singleShot(0, guarded([&scene, field, value, &ran] {
      auto* dialog = scene.window.findChild<QDialog*>(QStringLiteral("textParagraphDialog"));
      CHECK(dialog != nullptr);
      const auto close = qScopeGuard([dialog] { dialog->reject(); });
      auto* spin = dialog->findChild<QDoubleSpinBox*>(QLatin1String(field));
      CHECK(spin != nullptr);
      spin->setValue(value);
      scene.settle();
      ran = true;
    }));
    button->click();
    scene.settle();
    CHECK(ran);
  };
  const auto before = formats();
  findings.expect(before.size() == 3U && !changed(), "the session before");
  for (const auto* field : {"textParagraphFirstLineIndentSpin", "textParagraphStartIndentSpin", "textParagraphEndIndentSpin"}) {
    set_in_panel(field, 30.0);
    findings.expect(formats() == before, std::string(field) + " changes the paragraphs");
    findings.expect(!changed(), std::string(field) + " marks the text as changed");
  }
  set_in_panel("textParagraphSpaceBeforeSpin", 30.0);
  const auto spaced = formats();
  findings.expect(changed() && spaced.size() == before.size(), "the space before does not reach the text");
  for (std::size_t index = 0; index < std::min(before.size(), spaced.size()); ++index) {
    const auto name = "paragraph " + std::to_string(index + 1U) + ": ";
    findings.expect_near(spaced[index].topMargin(), 30.0, 0.01, name + "the space before it");
    findings.expect(spaced[index].textIndent() == before[index].textIndent() &&
                        spaced[index].leftMargin() == before[index].leftMargin() &&
                        spaced[index].rightMargin() == before[index].rightMargin(),
                    name + "the space before changes its indents");
  }
  scene.commit();
  findings.finish();
}

void ui_script_text_fit_lines() {
  Scene scene(poster(kThreeLines, QStringLiteral(", fitLines: {width: 300, wordGap: 1.5}")));
  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    const d = app.activeDocument;
    const t = d.activeLayer;
    const show = l => JSON.stringify(l.textFitLines);
    console.log('made=' + show(t) + ' box=' + t.textBox.width);
    t.textFitLines = {width: 420, lineGap: 0.5};
    console.log('set=' + show(t) + ' box=' + t.textBox.width);
    t.textFitLines = {width: 360};
    console.log('narrow=' + show(t) + ' box=' + t.textBox.width);
    t.textFitLines = null;
    console.log('off=' + show(t) + ' sizes=' + (t.textRuns[0].size > t.textRuns[2].size));
    t.textFitLines = true;
    console.log('again=' + show(t));
    t.textFitLines = false;
    t.textFitLines = false;
    console.log('false=' + show(t));
    console.log('pixels=' + show(d.addLayer('Pixels')));
    const plain = d.addTextLayer('WORDS\nHERE', {font: 'Carlito', size: 30, x: 60, y: 500});
    console.log('plain=' + show(plain));
    plain.textFitLines = true;
    console.log('point=' + (plain.textFitLines.width > 60 && plain.textFitLines.width < 130));
  )JS")));
  for (const auto* line :
       {"made={\"width\":300,\"wordGap\":1.5,\"lineGap\":0.25} box=300", "set={\"width\":420,\"wordGap\":1.5,\"lineGap\":0.5} box=420",
        "narrow={\"width\":360,\"wordGap\":1.5,\"lineGap\":0.5} box=360", "off=null sizes=true",
        "again={\"width\":360,\"wordGap\":1.5,\"lineGap\":0.5}", "false=null", "pixels=null", "plain=null", "point=true"}) {
    if (!backlog_contains(scene.window, QLatin1String(line))) {
      std::printf("  missing: %s\n", line);
      CHECK(false);
    }
  }
}

// Saved as ordinary text with the size of every line; live again in Patchy, and only while nobody changed it.
void ui_text_fit_lines_return_from_a_psd() {
  Findings findings;
  Scene scene(poster(kThreeLines, QStringLiteral(", box: {width: 400, height: 200}, fitLines: {wordGap: 1.5, lineGap: 0.4}")));
  const auto before = scene.lines();
  ensure_artifact_dir();
  const auto path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("text_fit_lines.psd"));
  CHECK(run_script(scene.window, QStringLiteral("if (!app.activeDocument.saveAs('%1')) throw new Error('psd');\n"
                                                "const o = app.open('%1');\n"
                                                "o.activeLayer = o.layers.find(l => l.name === 'Poster');")
                                     .arg(path)));
  scene.canvas = require_canvas(scene.window);
  scene.canvas->set_zoom(1.0);
  scene.settle();
  findings.expect(scene.setting() == (TextFitLines{true, 1.5, 0.4}), "the reopened setting");
  findings.expect(!patchy::layer_is_photoshop_dynamic_text(scene.layer()), "the file has a Photoshop Dynamic Text");
  findings.expect(scene.lines() == before, "the reopened layer shows" + described(scene.lines()) + ", not" + described(before));
  scene.script(QStringLiteral("poster.rerenderText();"));
  findings.expect(scene.lines() == before, "drawn again it shows" + described(scene.lines()) + ", not" + described(before));
  scene.open();
  scene.select(3, 3);
  scene.type(QStringLiteral(" MORE"));
  scene.commit();
  expect_lines_fill(findings, scene.lines(), 3U, 60, 400, "the reopened text after typing");

  // Turned and stretched text keeps it too.
  auto& document = scene.document();
  const auto stored = [&](const char* key) { return scene.layer().metadata().at(key); };
  document.find_layer(scene.layer().id())->metadata()[patchy::kLayerMetadataTextTransform] = "0.8 0.3 -0.3 0.8 200 90";
  scene.script(QStringLiteral("poster.rerenderText();"));
  const auto width = stored(patchy::kLayerMetadataTextBoxWidth);
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(scene.document()));
  const auto* turned = layer_named(reread, "Poster");
  CHECK(turned != nullptr);
  const auto setting = patchy::text_fit_lines_for_layer(*turned);
  findings.expect(setting == (TextFitLines{true, 1.5, 0.4}),
                  "turned text comes back " + std::string(setting.has_value() ? "changed" : "without the setting") + ", " +
                      turned->metadata().at(patchy::kLayerMetadataTextBoxWidth) + " px wide, not " + width);
  findings.finish();
}

}  // namespace

std::vector<patchy::test::TestCase> text_fit_lines_ui_tests() {
  return {
      {"ui_text_fit_lines_are_as_wide_as_the_box", ui_text_fit_lines_are_as_wide_as_the_box},
      {"ui_text_fit_lines_keep_short_and_empty_lines_in_bounds", ui_text_fit_lines_keep_short_and_empty_lines_in_bounds},
      {"ui_text_fit_lines_measure_what_is_drawn", ui_text_fit_lines_measure_what_is_drawn},
      {"ui_text_fit_lines_draw_emoji_in_color", ui_text_fit_lines_draw_emoji_in_color},
      {"ui_text_fit_lines_follow_typing", ui_text_fit_lines_follow_typing},
      {"ui_text_fit_lines_follow_the_box", ui_text_fit_lines_follow_the_box},
      {"ui_text_fit_lines_gaps", ui_text_fit_lines_gaps},
      {"ui_text_fit_lines_panel_and_menu", ui_text_fit_lines_panel_and_menu},
      {"ui_text_fit_lines_refusals", ui_text_fit_lines_refusals},
      {"ui_text_fit_lines_leave_indents_alone", ui_text_fit_lines_leave_indents_alone},
      {"ui_script_text_fit_lines", ui_script_text_fit_lines},
      {"ui_text_fit_lines_return_from_a_psd", ui_text_fit_lines_return_from_a_psd},
  };
}
