// What a text session does with the format of each letter when text is typed, pasted, composed or
// restyled over letters of several sizes and baseline shifts (docs/text-tool-layout.md, "The
// typing format"). Text put in place of a selection takes one format, the first selected letter's,
// whichever way the selection was made; every letter that was not touched keeps its own; and the
// caret stands where the next letter will be drawn.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/text_document.hpp"
#include "ui/text_layout.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QImage>
#include <QInputMethodEvent>
#include <QMimeData>
#include <QPolygonF>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

const QString kStory = QStringLiteral("Dungeon\n  Scroll");

struct Run {
  int start{0};
  int length{0};
  double size{0.0};
  double shift{0.0};
};

// "D" and "S" large, "ungeon" raised, "croll" raised far more, as in the reported title.
const std::vector<Run> kRuns = {{0, 1, 78.0, 0.0}, {1, 7, 60.0, 26.0}, {8, 2, 60.0, 0.0},
                                {10, 1, 78.0, 42.0}, {11, 5, 60.0, 72.0}};

// One letter of the session, in document pixels.
struct Letter {
  QChar character;
  double size{0.0};
  double shift{0.0};
  QString family;
  bool operator==(const Letter& other) const {
    return character == other.character && std::abs(size - other.size) < 0.02 && std::abs(shift - other.shift) < 0.02 &&
           family == other.family;
  }
  [[nodiscard]] bool same_format(const Letter& other) const {
    return std::abs(size - other.size) < 0.02 && std::abs(shift - other.shift) < 0.02 && family == other.family;
  }
};

std::string text_of(const Letter& letter) {
  return std::string(1, '\'') + (letter.character == QChar::ParagraphSeparator ? '/' : letter.character.toLatin1()) +
         "' " + std::to_string(letter.size).substr(0, 5) + " px, shift " + std::to_string(letter.shift).substr(0, 5);
}

struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};

  explicit Scene(bool boxed, bool photoshop_layout = false) {
    register_family();
    show_window(window);
    window.resize(1200, 860);
    CHECK(run_script(window, QStringLiteral("const d = app.newDocument(720, 480, {name: 'Typing'});\n"
                                            "d.addTextLayer('Dungeon\\n  Scroll', {font: 'Carlito', size: 60, x: 80,"
                                            " y: 110, color: '#1040c0'%1}).name = 'Title';")
                                 .arg(boxed ? QStringLiteral(", box: {width: 480, height: 300}") : QString())));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    auto runs = QStringLiteral("v8");
    for (const auto& run : kRuns) {
      runs += QStringLiteral("\n%1\t%2\t%3\t0\t0\t#1040c0\tCarlito\tauto\t0\t1\t1\t0\t\t0\t0\t%4")
                  .arg(run.start)
                  .arg(run.length)
                  .arg(run.size)
                  .arg(run.shift);
    }
    auto* title = document().find_layer(layer().id());
    title->metadata()[patchy::kLayerMetadataTextRuns] = runs.toStdString();
    if (photoshop_layout) {
      title->metadata()[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
    }
    document().set_active_layer(title->id());
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
    MainWindowTestAccess::mark_active_session_saved(window);
    require_action(window, "toolTypeAction")->trigger();
    settle();
  }

  static void register_family() {
    static const bool registered = [] {
      patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
      const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
      for (const auto* file : {"carlito/Carlito-Regular.ttf", "carlito/Carlito-Bold.ttf",
                               "montserrat/Montserrat-Regular.ttf", "montserrat/Montserrat-Bold.ttf"}) {
        CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
      }
      return true;
    }();
    (void)registered;
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer() {
    const auto* found = layer_named(std::as_const(document()), "Title");
    CHECK(found != nullptr);
    return *found;
  }
  [[nodiscard]] QTextEdit* editor() const {
    return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  }

  void settle() {
    QApplication::processEvents();
    if (editor() != nullptr) {
      (void)wait_for_text_editor_settled(*canvas, 3000);
    }
    CHECK(process_events_until([this] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  }

  QTextEdit* open() {
    MainWindowTestAccess::edit_text_layer(window, layer().id());
    settle();
    auto* session = editor();
    CHECK(session != nullptr);
    return session;
  }

  void select(int anchor, int position) {
    auto cursor = editor()->textCursor();
    cursor.setPosition(anchor);
    cursor.setPosition(position, QTextCursor::KeepAnchor);
    editor()->setTextCursor(cursor);
    settle();
  }

  void type(const QString& text) {
    for (const auto character : text) {
      QTest::keyClick(editor(), character.toLatin1());
    }
    settle();
  }

  void press(int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QTest::keyClick(editor(), static_cast<Qt::Key>(key), modifiers);
    settle();
  }

  void apply() {
    press_apply(*editor());
    (void)wait_for_text_editor_closed(*canvas, 3000);
    settle();
    CHECK(editor() == nullptr);
  }

  static void press_apply(QTextEdit& editor) { send_key_press(editor, Qt::Key_Return, Qt::ControlModifier); }

  [[nodiscard]] static Letter letter_of(const QTextCharFormat& format, QChar character, double zoom) {
    const auto exact = format.property(patchy::ui::kTextExactSizeFormatProperty).toDouble();
    return Letter{character, (exact > 0.0 ? exact : static_cast<double>(format.font().pixelSize())) / zoom,
                  format.property(patchy::ui::kTextBaselineShiftFormatProperty).toDouble() / zoom,
                  patchy::ui::text_display_family_from_format(format, QString())};
  }

  // Every letter of the session with its format, without the line breaks.
  [[nodiscard]] std::vector<Letter> letters() const {
    std::vector<Letter> out;
    const auto zoom = canvas->zoom();
    for (auto block = editor()->document()->begin(); block.isValid(); block = block.next()) {
      for (auto part = block.begin(); !part.atEnd(); ++part) {
        for (const auto character : part.fragment().text()) {
          out.push_back(letter_of(part.fragment().charFormat(), character, zoom));
        }
      }
    }
    return out;
  }

  // The caret as drawn, in canvas pixels: the flat editor's rect or the overlay's polygon.
  [[nodiscard]] QRectF caret() const {
    if (editor()->property("patchy.transformedPreviewOverlayActive").toBool()) {
      QPolygonF polygon;
      if (auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay")); overlay != nullptr) {
        for (const auto& point : overlay->property("patchy.transformedTextCaretPolygon").toList()) {
          polygon << point.toPointF();
        }
      }
      return polygon.boundingRect();
    }
    const auto rect = editor()->property("patchy.previewCaretRect").toRect();
    return QRectF(QPointF(editor()->viewport()->mapTo(canvas, rect.topLeft())), QSizeF(rect.size()));
  }
};

// Collects what is wrong, so one run names every case.
struct Findings {
  std::vector<std::string> wrong;

  void expect(bool held, const std::string& what) {
    if (!held) {
      wrong.push_back(what);
    }
  }

  void expect_letters(const std::vector<Letter>& found, const std::vector<Letter>& wanted, const std::string& what) {
    if (found.size() != wanted.size()) {
      wrong.push_back(what + ": " + std::to_string(found.size()) + " letters, not " + std::to_string(wanted.size()));
      return;
    }
    for (std::size_t index = 0; index < found.size(); ++index) {
      if (!(found[index] == wanted[index])) {
        wrong.push_back(what + ": letter " + std::to_string(index) + " is " + text_of(found[index]) + ", not " +
                        text_of(wanted[index]));
        return;
      }
    }
  }

  void finish() const {
    for (const auto& line : wrong) {
      std::cout << "  " << line << '\n';
    }
    CHECK(wrong.empty());
  }
};

// The letters of the story from its runs, without the line break.
std::vector<Letter> story_letters() {
  std::vector<Letter> out;
  for (const auto& run : kRuns) {
    for (int index = run.start; index < run.start + run.length; ++index) {
      if (kStory.at(index) != QLatin1Char('\n')) {
        out.push_back({kStory.at(index), run.size, run.shift, QStringLiteral("Carlito")});
      }
    }
  }
  return out;
}

// The letters left when [start, end) of the story is replaced by `text` in the format of the first
// letter selected.
std::vector<Letter> replaced(int start, int end, const QString& text) {
  std::vector<Letter> before;
  std::vector<Letter> after;
  Letter format;
  bool found = false;
  const auto letters = story_letters();
  for (int position = 0, index = 0; position < kStory.size(); ++position) {
    if (kStory.at(position) == QLatin1Char('\n')) {
      continue;
    }
    const auto& letter = letters[static_cast<std::size_t>(index++)];
    if (position < start) {
      before.push_back(letter);
    } else if (position >= end) {
      after.push_back(letter);
    } else if (!found) {
      format = letter;
      found = true;
    }
  }
  CHECK(found);
  for (const auto character : text) {
    if (character == QLatin1Char('\n')) {
      continue;
    }
    auto letter = format;
    letter.character = character;
    before.push_back(letter);
  }
  before.insert(before.end(), after.begin(), after.end());
  return before;
}

struct Selection {
  const char* name;
  int anchor;
  int position;
  [[nodiscard]] int start() const { return std::min(anchor, position); }
  [[nodiscard]] int end() const { return std::max(anchor, position); }
};

// In a word, over the line break into letters raised further, the whole text, from the line break
// on, from the spaces into the large letter; each made forward and backward.
const std::vector<Selection> kSelections = {
    {"in the word", 2, 6},      {"in the word, backward", 6, 2},    {"over two lines", 2, 13},
    {"over two lines, backward", 13, 2}, {"everything", 0, 16},     {"everything, backward", 16, 0},
    {"from the line break", 7, 12},      {"from the line break, backward", 12, 7},
    {"from the spaces", 8, 11}, {"from the first letter", 0, 3},    {"to the end", 11, 16}};

void ui_text_session_typing_over_letters_takes_the_first_ones_format() {
  Findings findings;
  for (const bool boxed : {true, false}) {
    for (const auto& selection : kSelections) {
      const auto what = std::string(boxed ? "box, " : "point, ") + selection.name;
      Scene scene(boxed);
      auto* editor = scene.open();
      findings.expect_letters(scene.letters(), story_letters(), what + ", opened");
      scene.select(selection.anchor, selection.position);
      scene.type(QStringLiteral("dd man"));
      const auto wanted = replaced(selection.start(), selection.end(), QStringLiteral("dd man"));
      findings.expect_letters(scene.letters(), wanted, what + ", typed");
      // Undo goes back through the user's own edits to the text as it was, and Redo returns.
      int steps = 0;
      while (editor->document()->isUndoAvailable() && steps < 20) {
        scene.press(Qt::Key_Z, Qt::ControlModifier);
        ++steps;
      }
      findings.expect(steps == 1, what + ": " + std::to_string(steps) + " undo steps for one typed text");
      findings.expect_letters(scene.letters(), story_letters(), what + ", undone");
      scene.press(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
      findings.expect_letters(scene.letters(), wanted, what + ", redone");
      // Applied, saved, reopened and edited again: the same letters.
      scene.apply();
      const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/text-session-typing.psd"));
      CHECK(MainWindowTestAccess::save_document_to_path(scene.window, path));
      MainWindowTestAccess::open_document_path(scene.window, path);
      scene.canvas = require_canvas(scene.window);
      scene.canvas->set_zoom(1.0);
      scene.settle();
      (void)scene.open();
      findings.expect_letters(scene.letters(), wanted, what + ", reopened");
    }
  }
  findings.finish();
}

// Delete or Backspace, a cut, a Return, a paste and an input method each replace the selection too.
void ui_text_session_every_way_of_replacing_letters_keeps_the_first_format() {
  Findings findings;
  struct Way {
    const char* name;
    std::function<void(Scene&)> act;
    QString text;
  };
  const auto compose = [](Scene& scene, const QString& preedit, const QString& committed) {
    QInputMethodEvent event(preedit, {});
    if (!committed.isEmpty()) {
      event.setCommitString(committed);
    }
    QApplication::sendEvent(scene.editor(), &event);
    scene.settle();
  };
  const std::vector<Way> ways = {
      {"Delete, then type",
       [](Scene& scene) {
         scene.press(Qt::Key_Delete);
         scene.type(QStringLiteral("ab"));
       },
       QStringLiteral("ab")},
      {"Backspace, then type",
       [](Scene& scene) {
         scene.press(Qt::Key_Backspace);
         scene.type(QStringLiteral("ab"));
       },
       QStringLiteral("ab")},
      {"cut, then type",
       [](Scene& scene) {
         scene.press(Qt::Key_X, Qt::ControlModifier);
         scene.type(QStringLiteral("ab"));
       },
       QStringLiteral("ab")},
      {"Return, then type",
       [](Scene& scene) {
         scene.press(Qt::Key_Return);
         scene.type(QStringLiteral("ab"));
       },
       QStringLiteral("\nab")},
      {"paste",
       [](Scene& scene) {
         auto* data = new QMimeData;
         data->setText(QStringLiteral("a pasted\nline"));
         QApplication::clipboard()->setMimeData(data);
         scene.press(Qt::Key_V, Qt::ControlModifier);
       },
       QStringLiteral("a pasted\nline")},
      {"paste, then type",
       [](Scene& scene) {
         auto* data = new QMimeData;
         data->setText(QStringLiteral("a p"));
         QApplication::clipboard()->setMimeData(data);
         scene.press(Qt::Key_V, Qt::ControlModifier);
         scene.type(QStringLiteral("q"));
       },
       QStringLiteral("a pq")},
      {"text from an input method",
       [compose](Scene& scene) { compose(scene, QString(), QStringLiteral("ab")); },
       QStringLiteral("ab")},
      {"a composition",
       [compose](Scene& scene) {
         compose(scene, QStringLiteral("a"), QString());
         compose(scene, QStringLiteral("ab"), QString());
         compose(scene, QString(), QStringLiteral("ab"));
         scene.type(QStringLiteral("c"));
       },
       QStringLiteral("abc")},
      {"Delete, a zoom, then type",
       [](Scene& scene) {
         scene.press(Qt::Key_Delete);
         scene.canvas->set_zoom(2.0);
         scene.settle();
         scene.type(QStringLiteral("a"));
         scene.canvas->set_zoom(0.5);
         scene.settle();
         scene.type(QStringLiteral("b"));
         scene.canvas->set_zoom(1.0);
         scene.settle();
       },
       QStringLiteral("ab")},
  };
  for (const bool boxed : {true, false}) {
    for (const auto& way : ways) {
      for (const auto& selection : {kSelections[0], kSelections[2], kSelections[3], kSelections[4], kSelections[9]}) {
        const auto what = std::string(boxed ? "box, " : "point, ") + way.name + ", " + selection.name;
        Scene scene(boxed);
        auto* editor = scene.open();
        scene.select(selection.anchor, selection.position);
        way.act(scene);
        findings.expect_letters(scene.letters(), replaced(selection.start(), selection.end(), way.text), what);
        for (int steps = 0; editor->document()->isUndoAvailable() && steps < 20; ++steps) {
          scene.press(Qt::Key_Z, Qt::ControlModifier);
        }
        findings.expect_letters(scene.letters(), story_letters(), what + ", undone");
      }
    }
  }
  findings.finish();
}

// Without a selection a letter goes on with the one before it, the first of a line with the letter
// it stands before; a caret that moved away and back forgets what was deleted there.
void ui_text_session_typing_at_a_caret_continues_the_letter_before() {
  Findings findings;
  for (const bool boxed : {true, false}) {
    const std::string kind = boxed ? "box, " : "point, ";
    for (const int position : {0, 1, 2, 7, 8, 10, 11, 16}) {
      Scene scene(boxed);
      (void)scene.open();
      scene.select(position, position);
      auto wanted = story_letters();
      const int index = position > 7 ? position - 1 : position;
      const bool line_start = position == 0 || position == 8;
      auto letter = wanted[static_cast<std::size_t>(line_start ? index : index - 1)];
      letter.character = QLatin1Char('x');
      wanted.insert(wanted.begin() + index, letter);
      scene.type(QStringLiteral("x"));
      findings.expect_letters(scene.letters(), wanted, kind + "caret at " + std::to_string(position));
    }
    {
      Scene scene(boxed);
      (void)scene.open();
      scene.select(2, 13);
      scene.press(Qt::Key_Delete);
      scene.press(Qt::Key_Right);
      scene.press(Qt::Key_Left);
      scene.press(Qt::Key_Right);
      scene.type(QStringLiteral("x"));
      const auto letters = scene.letters();
      // "Du" + "oll": after "o" the letter goes on with it.
      findings.expect(letters.size() == 6U && letters[3].character == QLatin1Char('x') &&
                          letters[3].same_format(letters[2]) && letters[3].shift == letters[4].shift,
                      kind + "after the caret moved, " + (letters.size() > 3U ? text_of(letters[3]) : "too few letters"));
    }
    {
      // A new line goes on with the letter it was made after, and so does what follows a line break.
      Scene scene(boxed);
      (void)scene.open();
      scene.select(16, 16);
      scene.press(Qt::Key_Return);
      scene.type(QStringLiteral("ab"));
      auto wanted = story_letters();
      for (const auto character : {QLatin1Char('a'), QLatin1Char('b')}) {
        auto letter = wanted.back();
        letter.character = character;
        wanted.push_back(letter);
      }
      findings.expect_letters(scene.letters(), wanted, kind + "a new line");
    }
  }
  findings.finish();
}

// The caret stands where the next letter is drawn: typing one letter leaves its top and height.
void ui_text_session_caret_shows_where_the_next_letter_goes() {
  Findings findings;
  for (const bool photoshop_layout : {false, true}) {
    for (const bool boxed : {true, false}) {
      for (const auto& selection : {kSelections[0], kSelections[2], kSelections[3], kSelections[7], kSelections[9]}) {
        const auto what = std::string(photoshop_layout ? "photoshop " : "natural ") + (boxed ? "box, " : "point, ") +
                          selection.name;
        Scene scene(boxed, photoshop_layout);
        (void)scene.open();
        scene.select(selection.anchor, selection.position);
        scene.press(Qt::Key_Delete);
        const auto waiting = scene.caret();
        // The editor stands at the text's origin, which a first line of another height moves.
        const auto expect_at_origin = [&](const std::string& when) {
          const QPoint origin(scene.editor()->property("patchy.documentTextX").toInt(),
                              scene.editor()->property("patchy.documentTextY").toInt());
          findings.expect(scene.editor()->pos() == scene.canvas->widget_position_for_document_point(origin),
                          what + when + ": the editor is not where its text is");
        };
        expect_at_origin(", letters removed");
        scene.type(QStringLiteral("n"));
        expect_at_origin(", a letter typed");
        const auto typed = scene.caret();
        if (std::abs(waiting.top() - typed.top()) > 1.5 || std::abs(waiting.height() - typed.height()) > 1.5) {
          findings.expect(false, what + ": the caret waits at " + std::to_string(waiting.top()) + ", " +
                                     std::to_string(waiting.height()) + " px tall, and typing puts it at " +
                                     std::to_string(typed.top()) + ", " + std::to_string(typed.height()) + " px tall");
        }
      }
    }
  }
  findings.finish();
}

// A setting of the options bar or the Character panel changes one thing about the selected letters.
// They used to come out all alike, in the size and shift of the last one.
void ui_text_session_settings_keep_each_selected_letters_own_format() {
  Findings findings;
  struct Setting {
    const char* name;
    std::function<void(Scene&)> act;
    bool family{false};
  };
  // The panel runs its own event loop until it closes, so a timer turns the control inside it.
  const auto spin = [](Scene& scene, const char* object, double value) {
    auto* button = scene.window.findChild<QPushButton*>(QStringLiteral("textCharacterButton"));
    CHECK(button != nullptr);
    bool drove = false;
    QTimer::singleShot(0, &scene.window, [&scene, &drove, object, value] {
      try {
        auto* dialog = find_top_level_dialog(QStringLiteral("textCharacterDialog"));
        CHECK(dialog != nullptr);
        if (auto* decimal = dialog->findChild<QDoubleSpinBox*>(QLatin1String(object)); decimal != nullptr) {
          decimal->setValue(value);
        } else {
          auto* whole = dialog->findChild<QSpinBox*>(QLatin1String(object));
          CHECK(whole != nullptr);
          whole->setValue(static_cast<int>(value));
        }
        scene.settle();
        drove = true;
        dialog->reject();
      } catch (...) {
        patchy::ui::unwind_non_modal_dialog_loop(std::current_exception());
      }
    });
    button->click();
    CHECK(drove);
    scene.settle();
  };
  const std::vector<Setting> settings = {
      {"tracking", [spin](Scene& scene) { spin(scene, "textCharacterTrackingSpin", 60.0); }},
      {"horizontal scale", [spin](Scene& scene) { spin(scene, "textCharacterHScaleSpin", 120.0); }},
      {"leading", [spin](Scene& scene) { spin(scene, "textCharacterLeadingSpin", 90.0); }},
      {"smoothing", [](Scene& scene) { require_action(scene.window, "typeAntiAliasSharpAction")->trigger(); }},
      {"faux bold",
       [](Scene& scene) {
         auto* button = scene.window.findChild<QPushButton*>(QStringLiteral("textFauxBoldButton"));
         CHECK(button != nullptr);
         if (button != nullptr) {
           button->click();
         }
       }},
      {"the Bold style",
       [](Scene& scene) {
         auto* styles = scene.window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
         CHECK(styles != nullptr);
         const int row = styles->findData(QStringLiteral("Bold"));
         CHECK(row >= 0);
         styles->setCurrentIndex(row);
         emit styles->activated(row);
       }},
      {"the font",
       [](Scene& scene) {
         auto* fonts = scene.window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
         CHECK(fonts != nullptr);
         fonts->setCurrentFont(QFont(QStringLiteral("Montserrat")));
         emit fonts->activated(fonts->currentIndex());
       },
       true},
  };
  for (const auto& setting : settings) {
    for (const auto& selection : {kSelections[2], kSelections[3], kSelections[4]}) {
      const auto what = std::string(setting.name) + ", " + selection.name;
      Scene scene(true);
      auto* editor = scene.open();
      scene.select(selection.anchor, selection.position);
      const auto revision = editor->document()->revision();
      setting.act(scene);
      scene.settle();
      findings.expect(editor->document()->revision() != revision, what + " changed nothing");
      auto wanted = story_letters();
      if (setting.family) {
        for (int position = selection.start(); position < selection.end(); ++position) {
          if (position != 7) {
            wanted[static_cast<std::size_t>(position > 7 ? position - 1 : position)].family = QStringLiteral("Montserrat");
          }
        }
      }
      findings.expect_letters(scene.letters(), wanted, what);
    }
  }
  findings.finish();
}

// Letters with a Horizontal and a Vertical scale keep both in the editor when they get another size, font
// or face (GitHub issue 901): the height is in the font's pixel size and the width in its stretch, which a
// new size or family replaced or left measured on the old font. Each change is one step for Undo.
void ui_text_session_glyph_scales_follow_a_new_size_font_and_face() {
  Findings findings;
  struct Change {
    const char* name;
    std::function<void(Scene&)> act;
  };
  const std::vector<Change> changes = {
      {"a new size",
       [](Scene& scene) {
         auto* size = scene.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
         CHECK(size != nullptr);
         size->setValue(44.0);
       }},
      {"the font",
       [](Scene& scene) {
         auto* fonts = scene.window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
         CHECK(fonts != nullptr);
         fonts->setCurrentFont(QFont(QStringLiteral("Montserrat")));
         emit fonts->activated(fonts->currentIndex());
       }},
      {"Ctrl+B", [](Scene& scene) { scene.press(Qt::Key_B, Qt::ControlModifier); }},
      {"the Bold style",
       [](Scene& scene) {
         auto* styles = scene.window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
         CHECK(styles != nullptr);
         const int row = styles->findData(QStringLiteral("Bold"));
         CHECK(row >= 0);
         styles->setCurrentIndex(row);
         emit styles->activated(row);
       }},
  };
  for (const auto& change : changes) {
    Scene scene(false);
    auto* title = scene.document().find_layer(scene.layer().id());
    title->metadata()[patchy::kLayerMetadataTextRuns] =
        "v8\n0\t3\t60\t0\t0\t#1040c0\tCarlito\tauto\t0\t1\t1\t0\t\t0\t0\t0"
        "\n3\t13\t60\t0\t0\t#1040c0\tCarlito\tauto\t0\t0.5\t2\t0\t\t0\t0\t0";
    auto* editor = scene.open();
    const auto formats = [editor] {
      std::vector<QTextCharFormat> out;
      for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
        for (auto part = block.begin(); !part.atEnd(); ++part) {
          out.push_back(part.fragment().charFormat());
        }
      }
      return out;
    };
    const auto before = formats();
    scene.select(0, static_cast<int>(kStory.size()));
    const auto revision = editor->document()->revision();
    change.act(scene);
    scene.settle();
    findings.expect(editor->document()->revision() != revision, std::string(change.name) + " changed nothing");
    const auto after = formats();
    findings.expect(after.size() == before.size(), std::string(change.name) + " joined or parted the letters");
    for (std::size_t index = 0; index < after.size(); ++index) {
      const auto& format = after[index];
      const double vertical = index == 0 ? 1.0 : 2.0;
      const double ratio = index == 0 ? 1.0 : 0.25;
      const double size = format.property(patchy::ui::kTextExactSizeFormatProperty).toDouble() * vertical;
      const double stretch = patchy::ui::font_advance_stretch(format.font());
      findings.expect(std::abs(format.font().pixelSize() - size) <= 0.5 && std::abs(stretch - ratio) < 0.01,
                      std::string(change.name) + " left part " + std::to_string(index) + " at " +
                          std::to_string(format.font().pixelSize()) + " px and " + std::to_string(stretch) + ", not " +
                          std::to_string(size) + " and " + std::to_string(ratio));
    }
    editor->undo();
    scene.settle();
    const auto undone = formats();
    bool back = undone.size() == before.size();
    for (std::size_t index = 0; back && index < undone.size(); ++index) {
      back = undone[index].font().pixelSize() == before[index].font().pixelSize() &&
             undone[index].font().families() == before[index].font().families() &&
             undone[index].font().bold() == before[index].font().bold();
    }
    findings.expect(back, std::string(change.name) + " takes more than one Undo");
  }
  findings.finish();
}

// The panels' fields show the first selected letter's (or paragraph's) values. A field changes its own
// setting only: the other letters keep the values it does not show. Its value typed again is meant for
// the letters that have another one, and does nothing where all have it.
void ui_text_panel_field_changes_only_its_own_setting() {
  Findings findings;
  // Opens a panel, whose own event loop runs until it closes, and works in it.
  const auto in_panel = [](Scene& scene, const char* button_name, const char* dialog_name,
                           const std::function<void(QDialog&)>& work) {
    auto* button = scene.window.findChild<QPushButton*>(QLatin1String(button_name));
    CHECK(button != nullptr);
    bool done = false;
    QTimer::singleShot(0, &scene.window, [&] {
      try {
        auto* dialog = find_top_level_dialog(QLatin1String(dialog_name));
        CHECK(dialog != nullptr);
        work(*dialog);
        scene.settle();
        done = true;
        dialog->reject();
      } catch (...) {
        patchy::ui::unwind_non_modal_dialog_loop(std::current_exception());
      }
    });
    button->click();
    CHECK(done);
    scene.settle();
  };
  const auto enter = [](QDialog& dialog, const char* field, const char* number) {
    auto* spin = dialog.findChild<QAbstractSpinBox*>(QLatin1String(field));
    CHECK(spin != nullptr);
    spin->setFocus();
    spin->selectAll();
    QTest::keyClicks(spin, QLatin1String(number));
    QTest::keyClick(spin, Qt::Key_Return);
    QApplication::processEvents();
  };
  const auto in_characters = [&](Scene& scene, const char* field, const char* number) {
    in_panel(scene, "textCharacterButton", "textCharacterDialog",
             [&](QDialog& dialog) { enter(dialog, field, number); });
  };
  const auto in_paragraphs = [&](Scene& scene, const char* field, const char* number) {
    in_panel(scene, "textParagraphButton", "textParagraphDialog",
             [&](QDialog& dialog) { enter(dialog, field, number); });
  };
  const auto letter_values = [](Scene& scene, int property) {
    std::vector<int> values;
    for (auto block = scene.editor()->document()->begin(); block.isValid(); block = block.next()) {
      for (auto part = block.begin(); !part.atEnd(); ++part) {
        const auto percent = qRound(100.0 * part.fragment().charFormat().property(property).toDouble());
        values.insert(values.end(), static_cast<std::size_t>(part.fragment().length()), percent);
      }
    }
    return values;
  };
  const auto shifted_letters = [](const std::vector<Letter>& letters) {
    return std::count_if(letters.begin(), letters.end(), [](const Letter& letter) { return letter.shift != 0.0; });
  };
  {
    Scene scene(true);
    (void)scene.open();
    scene.select(0, 3);
    in_characters(scene, "textCharacterVScaleSpin", "80");
    scene.select(3, 7);
    in_characters(scene, "textCharacterVScaleSpin", "130");
    in_characters(scene, "textCharacterHScaleSpin", "90");
    scene.select(0, 7);
    in_characters(scene, "textCharacterHScaleSpin", "120");
    const auto tall = letter_values(scene, patchy::ui::kTextVerticalScaleFormatProperty);
    const auto wide = letter_values(scene, patchy::ui::kTextHorizontalScaleFormatProperty);
    for (std::size_t index = 0; index < 7; ++index) {
      findings.expect(tall[index] == (index < 3 ? 80 : 130) && wide[index] == 120,
                      "letter " + std::to_string(index) + " is " + std::to_string(wide[index]) + "% wide and " +
                          std::to_string(tall[index]) + "% high");
    }
    findings.expect_letters(scene.letters(), story_letters(), "after the scales");
    // The field says 80: typed again it is for the letters at 130.
    in_characters(scene, "textCharacterVScaleSpin", "80");
    for (const auto value : letter_values(scene, patchy::ui::kTextVerticalScaleFormatProperty)) {
      findings.expect(value == 80 || value == 0 || value == 100, "80% typed again left a letter at " + std::to_string(value) + "%");
    }
  }
  {
    // The way back from raised letters: all of them selected, 0 typed where the first letter has 0.
    Scene scene(true);
    (void)scene.open();
    scene.select(0, 16);
    findings.expect(shifted_letters(scene.letters()) > 0, "no letter is raised");
    in_characters(scene, "textCharacterBaselineShiftSpin", "0");
    findings.expect(shifted_letters(scene.letters()) == 0, "0 typed over 0 left raised letters");
    const auto revision = scene.editor()->document()->revision();
    in_characters(scene, "textCharacterBaselineShiftSpin", "0");
    findings.expect(scene.editor()->document()->revision() == revision, "0 typed where all have 0 changed something");
  }
  {
    // A caret alone stands for the whole text in this panel, for a value typed again too.
    Scene scene(true);
    (void)scene.open();
    scene.select(1, 1);
    in_characters(scene, "textCharacterBaselineShiftSpin", "0");
    findings.expect(shifted_letters(scene.letters()) == 0, "0 typed at a caret left raised letters");
  }
  {
    // The same with only the layer selected, as one undo step.
    Scene scene(true);
    MainWindowTestAccess::refresh_layer_ui(scene.window);
    const auto steps = MainWindowTestAccess::active_session_undo_depth(scene.window);
    in_characters(scene, "textCharacterBaselineShiftSpin", "0");
    in_characters(scene, "textCharacterBaselineShiftSpin", "0");
    findings.expect(MainWindowTestAccess::active_session_undo_depth(scene.window) == steps + 1U,
                    "0 typed twice for the layer is not one undo step");
    (void)scene.open();
    findings.expect(shifted_letters(scene.letters()) == 0, "0 typed for the layer left raised letters");
  }
  {
    // Two paragraphs, the second with space before it: an indent for both leaves that space alone.
    Scene scene(true);
    (void)scene.open();
    const auto blocks = [&scene] {
      const auto first = scene.editor()->document()->begin();
      return std::pair{first.blockFormat(), first.next().blockFormat()};
    };
    scene.select(10, 10);
    in_paragraphs(scene, "textParagraphSpaceBeforeSpin", "12");
    const auto space = blocks().second.topMargin();
    findings.expect(space > 0.0 && blocks().first.topMargin() == 0.0, "the space before is not the second paragraph's");
    scene.select(2, 12);
    in_paragraphs(scene, "textParagraphStartIndentSpin", "9");
    findings.expect(blocks().first.leftMargin() > 0.0 && blocks().second.leftMargin() == blocks().first.leftMargin(),
                    "the indent is not both paragraphs'");
    findings.expect(blocks().first.topMargin() == 0.0 && blocks().second.topMargin() == space,
                    "an indent changed the space before");
    // The field shows the caret's paragraph.
    scene.select(12, 2);
    in_paragraphs(scene, "textParagraphSpaceBeforeSpin", "0");
    findings.expect(blocks().second.topMargin() == 0.0, "0 typed over 0 left the space before");
  }
  findings.finish();
}

// A whole page as drawn, without the session's box, caret and highlight.
QImage page_of(Scene& scene) {
  return patchy::ui::qimage_from_document(std::as_const(scene.document()), true).convertToFormat(QImage::Format_RGBA8888);
}

// The offscreen platform draws a face at a size it has just loaded with slightly different edges
// (up to 12 of 255); a letter that moved by any part of a pixel differs by far more.
bool same_letters(const QImage& left, const QImage& right) {
  if (left.size() != right.size()) {
    return false;
  }
  for (int y = 0; y < left.height(); ++y) {
    for (int x = 0; x < left.width(); ++x) {
      if (std::abs(qGray(left.pixel(x, y)) - qGray(right.pixel(x, y))) > 16) {
        return false;
      }
    }
  }
  return true;
}

// The bounds of what is not the white of the page.
QRect ink_of(const QImage& page) {
  QRect ink;
  for (int y = 0; y < page.height(); ++y) {
    for (int x = 0; x < page.width(); ++x) {
      if (qGray(page.pixel(x, y)) < 200) {
        ink = ink.united(QRect(x, y, 1, 1));
      }
    }
  }
  return ink;
}

// Where the applied layer's first line starts (or has its middle, centred) on its baseline, in
// document pixels.
QPointF first_baseline_of(const patchy::Layer& layer) {
  const auto& metadata = layer.metadata();
  const auto transform = metadata.find(patchy::kLayerMetadataTextTransform);
  const auto baseline = metadata.find(patchy::kLayerMetadataTextFirstBaseline);
  const auto middle = metadata.find(patchy::kLayerMetadataTextAnchorX);
  CHECK(transform != metadata.end());
  CHECK(baseline != metadata.end());
  const auto matrix = patchy::parse_layer_affine_transform(transform->second);
  CHECK(matrix.has_value());
  return QTransform((*matrix)[0], (*matrix)[1], (*matrix)[2], (*matrix)[3], (*matrix)[4], (*matrix)[5])
      .map(QPointF(middle == metadata.end() ? 0.0 : std::atof(middle->second.c_str()),
                   std::atof(baseline->second.c_str())));
}

// Turned point text saved as a PSD, opened again and moved by Free Transform: it lands where it was
// moved to. It used to jump by some 80 pixels, placed by a box far larger than its letters.
void ui_text_point_psd_turned_text_moves_with_free_transform_after_reopening() {
  Findings findings;
  for (const auto* matrix : {"0.8660254, 0.5, -0.5, 0.8660254, 60, -110", "0.2588190, -0.9659258, 0.9659258, 0.2588190, 20, 420",
                             "-0.9396926, -0.3420201, 0.3420201, -0.9396926, 560, 400", "1, 0, -0.3, 1, 60, 0"}) {
    Scene scene(false);
    CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.activeLayer.transform({matrix: [%1]});")
                                       .arg(QLatin1String(matrix))));
    scene.settle();
    const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/text-turned-place.psd"));
    CHECK(MainWindowTestAccess::save_document_to_path(scene.window, path));
    MainWindowTestAccess::open_document_path(scene.window, path);
    scene.canvas = require_canvas(scene.window);
    scene.canvas->set_zoom(1.0);
    scene.settle();
    const auto before = scene.layer().bounds();
    CHECK(run_script(scene.window,
                     QStringLiteral("app.activeDocument.activeLayer.transform({matrix: [1, 0, 0, 1, 10, 7]});")));
    scene.settle();
    const auto after = scene.layer().bounds();
    findings.expect(std::abs(after.x - before.x - 10) <= 1 && std::abs(after.y - before.y - 7) <= 1 &&
                        std::abs(after.width - before.width) <= 1 && std::abs(after.height - before.height) <= 1,
                    std::string(matrix) + ": moved by " + std::to_string(after.x - before.x) + ", " +
                        std::to_string(after.y - before.y) + " from " + std::to_string(before.width) + " x " +
                        std::to_string(before.height) + " to " + std::to_string(after.width) + " x " +
                        std::to_string(after.height));
  }
  findings.finish();
}

// Point text under a scale, a turn or a slant, as titles in a file often are: letters typed over
// others, a large letter taken away and another font leave the first baseline and the line starts
// (the middles, for centred lines) where they are. The whole text used to jump, because each new
// render was put where the top of the letters had been.
void ui_text_session_transformed_point_text_stays_in_place() {
  Findings findings;
  struct Edit {
    const char* name;
    std::function<void(Scene&)> act;
  };
  const std::vector<Edit> edits = {
      {"taller letters",
       [](Scene& scene) {
         scene.select(2, 6);
         scene.type(QStringLiteral("dd man"));
       }},
      {"the large letter removed",
       [](Scene& scene) {
         scene.select(0, 1);
         scene.press(Qt::Key_Delete);
       }},
      {"a larger letter at the start",
       [](Scene& scene) {
         scene.select(1, 3);
         auto format = scene.editor()->currentCharFormat();
         auto* size = scene.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
         CHECK(size != nullptr);
         size->setValue(size->value() * 2.0);
         scene.settle();
       }},
      {"another font",
       [](Scene& scene) {
         scene.select(0, 16);
         auto* fonts = scene.window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
         CHECK(fonts != nullptr);
         fonts->setCurrentFont(QFont(QStringLiteral("Montserrat")));
         emit fonts->activated(fonts->currentIndex());
         scene.settle();
       }},
  };
  enum class Origin { Drawn, Imported, ImportedWithoutBounds };
  for (const auto& [shape, matrix] :
       {std::pair{"scaled and slanted", "0.5625, 0, -0.0387, 0.5625, 60, 60"}, std::pair{"scaled", "1.5, 0, 0, 1.5, -60, -90"},
        std::pair{"turned", "0.9, 0.2, -0.2, 0.9, 60, -10"}}) {
    for (const bool centred : {false, true}) {
      for (const auto& [from, origin] : {std::pair{"drawn here", Origin::Drawn}, std::pair{"from a file", Origin::Imported},
                                         std::pair{"from an old file", Origin::ImportedWithoutBounds}}) {
        // The layer as it is before the edit.
        const auto numbers = QString::fromLatin1(matrix);
        const auto source = origin;
        const auto prepare = [centred, numbers, source](Scene& scene) {
          CHECK(run_script(scene.window,
                           QStringLiteral("const l = app.activeDocument.activeLayer;\n%1l.transform({matrix: [%2]});")
                               .arg(centred ? QStringLiteral("l.textAlign = 'center';\n") : QString(),
                                    numbers)));
          scene.settle();
          if (source != Origin::Drawn) {
            const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/text-session-place.psd"));
            CHECK(MainWindowTestAccess::save_document_to_path(scene.window, path));
            MainWindowTestAccess::open_document_path(scene.window, path);
            scene.canvas = require_canvas(scene.window);
            scene.canvas->set_zoom(1.0);
            scene.settle();
            auto& metadata = scene.document().find_layer(scene.layer().id())->metadata();
            CHECK(metadata.contains(patchy::kLayerMetadataPsdTextTransform));
            CHECK(metadata.contains(patchy::kLayerMetadataPsdTextBoundingBox));
            if (source == Origin::ImportedWithoutBounds) {
              metadata.erase(patchy::kLayerMetadataPsdTextBoundingBox);
              metadata.erase(patchy::kLayerMetadataPsdTextBounds);
            }
          }
        };
        const auto kind = std::string(shape) + (centred ? ", centred, " : ", ") + from;
        const bool flat = std::string(shape) == "scaled";
        // Applied with nothing changed.
        Scene still(false);
        prepare(still);
        const auto drawn = page_of(still);
        (void)still.open();
        if (!flat) {
          // The session's own drawing takes the place of the one the layer had.
          still.select(2, 2);
          still.type(QStringLiteral("x"));
          still.press(Qt::Key_Backspace);
          findings.expect(same_letters(page_of(still), drawn), kind + ": the first edit moved the text");
        }
        still.apply();
        const auto page = page_of(still);
        const auto place = first_baseline_of(still.layer());
        for (const auto& edit : edits) {
          const auto what = kind + ", " + edit.name;
          Scene scene(false);
          prepare(scene);
          (void)scene.open();
          scene.select(2, 2);
          const int before_letters =
              static_cast<int>(std::floor(scene.canvas->document_point_for_widget_position(scene.caret().topLeft()).x())) - 4;
          edit.act(scene);
          if (edit.name == edits.front().name && !centred) {
            // The letters before the typed ones stay as they are.
            const QRect kept(0, 0, before_letters, page.height());
            findings.expect(before_letters > 60 && same_letters(page_of(scene).copy(kept), page.copy(kept)),
                            what + ": the letters before them moved");
          }
          scene.apply();
          const auto check = [&](const std::string& when, int edits_made) {
            const auto off = first_baseline_of(scene.layer()) - place;
            // A scale alone becomes the letters' size, and upright text starts on whole pixels, so
            // each edit may round it once.
            const double slack = flat ? 0.5 + 0.5 * edits_made : 1e-6;
            findings.expect(std::abs(off.x()) <= slack && std::abs(off.y()) <= slack,
                            what + when + ": the first line moved by " + std::to_string(off.x()) + ", " +
                                std::to_string(off.y()));
          };
          check("", 1);
          // Edited again: the box fits the letters, and the text still stays.
          (void)scene.open();
          QPolygonF box;
          if (auto* overlay = scene.canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
              overlay != nullptr) {
            const auto corners = overlay->property("patchy.transformedTextEditorPolygon").toList();
            for (const auto& corner : corners) {
              box << scene.canvas->document_point_for_widget_position(corner.toPointF());
            }
          }
          const auto ink = QRectF(ink_of(page_of(scene)));
          const auto shown = box.boundingRect();
          // A turned box reaches past the letters at its corners.
          const double room = std::string(shape) == "turned" ? 0.2 * std::max(ink.width(), ink.height()) + 6.0 : 8.0;
          findings.expect(flat || (shown.adjusted(-3, -3, 3, 3).contains(ink) &&
                                   ink.adjusted(-room, -room, room, room).contains(shown)),
                          what + ": the box is " + std::to_string(shown.width()) + " x " + std::to_string(shown.height()) +
                              " around letters of " + std::to_string(ink.width()) + " x " + std::to_string(ink.height()));
          scene.select(0, 1);
          scene.press(Qt::Key_Delete);
          scene.apply();
          check(", edited again", 2);
        }
      }
    }
  }
  findings.finish();
}

}  // namespace

std::vector<patchy::test::TestCase> text_session_typing_tests() {
  return {
      {"ui_text_session_typing_over_letters_takes_the_first_ones_format",
       ui_text_session_typing_over_letters_takes_the_first_ones_format},
      {"ui_text_session_every_way_of_replacing_letters_keeps_the_first_format",
       ui_text_session_every_way_of_replacing_letters_keeps_the_first_format},
      {"ui_text_session_typing_at_a_caret_continues_the_letter_before",
       ui_text_session_typing_at_a_caret_continues_the_letter_before},
      {"ui_text_session_caret_shows_where_the_next_letter_goes",
       ui_text_session_caret_shows_where_the_next_letter_goes},
      {"ui_text_session_settings_keep_each_selected_letters_own_format",
       ui_text_session_settings_keep_each_selected_letters_own_format},
      {"ui_text_session_glyph_scales_follow_a_new_size_font_and_face",
       ui_text_session_glyph_scales_follow_a_new_size_font_and_face},
      {"ui_text_panel_field_changes_only_its_own_setting", ui_text_panel_field_changes_only_its_own_setting},
      {"ui_text_session_transformed_point_text_stays_in_place", ui_text_session_transformed_point_text_stays_in_place},
      {"ui_text_point_psd_turned_text_moves_with_free_transform_after_reopening",
       ui_text_point_psd_turned_text_moves_with_free_transform_after_reopening},
  };
}
