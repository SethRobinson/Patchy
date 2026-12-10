// Edit > Find and Replace Text (GitHub issue 804; docs/text-find-replace.md): the matcher, the
// replace that keeps the formatting around a match, Replace All across text layers as one undo
// step with locked layers skipped, the script calls for both, and the window.
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/find_replace_text_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/script_engine.hpp"
#include "ui/text_find_replace.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFont>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

using patchy::ui::FindReplaceTextDialog;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::ScriptEngineHost;
using patchy::ui::TextFindMatch;
using patchy::ui::TextFindOptions;

QJsonValue run_script(MainWindow& window, const QString& code) {
  auto& host = window.script_engine_host();
  ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("find-replace-text-test");
  options.unattended = true;
  const bool started = host.run_source(
      QStringLiteral("function check(v,m){if(!v)throw Error(m||'check failed');}"
                     "function reject(f){var bad=false;try{f();}catch(e){bad=true;}check(bad,'expected refusal');}\n") +
          code,
      std::move(options));
  CHECK(started);
  QElapsedTimer timer;
  timer.start();
  while (host.run_active() && timer.elapsed() < 30000) {
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  }
  CHECK(!host.run_active());
  if (host.last_run_had_error()) {
    for (const auto& message : host.message_backlog()) {
      std::fprintf(stderr, "%s\n", message.toUtf8().constData());
    }
  }
  CHECK(!host.last_run_had_error());
  return host.last_result();
}

const patchy::Layer* find_named(const std::vector<patchy::Layer>& layers, const std::string& name) {
  for (const auto& layer : layers) {
    if (layer.name() == name) {
      return &layer;
    }
    if (const auto* found = find_named(layer.children(), name); found != nullptr) {
      return found;
    }
  }
  return nullptr;
}

// An absolute "/" path below test-artifacts, as a script's saveAs wants it.
QString artifact_file(const char* name) {
  patchy::test::ui::ensure_artifact_dir();
  return QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/") + QLatin1String(name));
}

QString layer_text(MainWindow& window, const std::string& name) {
  const auto* layer = find_named(std::as_const(MainWindowTestAccess::document(window)).layers(), name);
  CHECK(layer != nullptr);
  return layer != nullptr ? patchy::ui::stored_layer_text(*layer) : QString();
}

QTextEdit* open_text_editor(MainWindow& window) {
  auto* canvas = MainWindowTestAccess::canvas(window);
  return canvas != nullptr ? canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) : nullptr;
}

std::vector<std::pair<int, int>> spans(const std::vector<TextFindMatch>& matches) {
  std::vector<std::pair<int, int>> out;
  for (const auto& match : matches) {
    out.emplace_back(match.start, match.length);
  }
  return out;
}

using Spans = std::vector<std::pair<int, int>>;

// A white document with four text layers, top to bottom in the Layers panel: "Locked" (pixels
// locked), "Mixed" (three runs: plain, bold red, plain), "Body" and "Title".
void build_find_document(MainWindow& window) {
  run_script(window, QStringLiteral(R"JS(
    var d = app.newDocument(900, 520);
    d.activeLayer.fill('#ffffff');
    d.addTextLayer('Summer Sale', {font: 'Arial', size: 64, x: 40, y: 30, color: '#202020'}).name = 'Title';
    d.addTextLayer('The sale ends Friday. Every sale item is final.',
                   {font: 'Arial', size: 30, x: 40, y: 150, color: '#3050a0'}).name = 'Body';
    d.addTextLayer([{text: 'Big '}, {text: 'SALE', bold: true, color: '#c02020', size: 54}, {text: ' on sale now'}],
                   {font: 'Arial', size: 36, x: 40, y: 250, color: '#207040'}).name = 'Mixed';
    var locked = d.addTextLayer('Sale terms apply', {font: 'Arial', size: 28, x: 40, y: 400, color: '#606060'});
    locked.name = 'Locked';
    locked.locked = true;
  )JS"));
}

// The matcher: case, whole words, matches that never overlap, text outside ASCII.
void ui_find_text_matches_case_words_and_unicode() {
  TextFindOptions any;
  TextFindOptions match_case;
  match_case.match_case = true;
  TextFindOptions words;
  words.whole_words = true;

  const QString text = QStringLiteral("Sale sale SALE wholesale sales");
  CHECK(spans(patchy::ui::find_text_matches(text, QStringLiteral("sale"), any)) ==
        (Spans{{0, 4}, {5, 4}, {10, 4}, {20, 4}, {25, 4}}));
  CHECK(spans(patchy::ui::find_text_matches(text, QStringLiteral("sale"), match_case)) ==
        (Spans{{5, 4}, {20, 4}, {25, 4}}));
  CHECK(spans(patchy::ui::find_text_matches(text, QStringLiteral("sale"), words)) == (Spans{{0, 4}, {5, 4}, {10, 4}}));
  // An end of the match that is punctuation is a boundary of its own.
  CHECK(spans(patchy::ui::find_text_matches(QStringLiteral("a(b)c (b)"), QStringLiteral("(b)"), words)) ==
        (Spans{{1, 3}, {6, 3}}));
  // A digit or an underscore continues a word.
  CHECK(patchy::ui::find_text_matches(QStringLiteral("sale2 sale_x"), QStringLiteral("sale"), words).empty());
  // Matches never overlap, and an empty needle matches nothing.
  CHECK(spans(patchy::ui::find_text_matches(QStringLiteral("aaaaa"), QStringLiteral("aa"), any)) ==
        (Spans{{0, 2}, {2, 2}}));
  CHECK(patchy::ui::find_text_matches(text, QString(), any).empty());
  CHECK(patchy::ui::find_text_matches(QString(), QStringLiteral("a"), any).empty());

  // Cyrillic and accented Latin fold case; CJK and an emoji (a surrogate pair) match exactly.
  const QString cyrillic = QString::fromUtf8("\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82, \xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");
  const QString privet_upper = QString::fromUtf8("\xd0\x9f\xd0\xa0\xd0\x98\xd0\x92\xd0\x95\xd0\xa2");
  CHECK(spans(patchy::ui::find_text_matches(cyrillic, privet_upper, any)) == (Spans{{0, 6}, {8, 6}}));
  CHECK(patchy::ui::find_text_matches(cyrillic, privet_upper, match_case).empty());
  const QString french = QString::fromUtf8("\xc3\x89" "COLE \xc3\xa9" "cole");
  CHECK(spans(patchy::ui::find_text_matches(french, QString::fromUtf8("\xc3\xa9" "cole"), any)) ==
        (Spans{{0, 5}, {6, 5}}));
  const QString cjk = QString::fromUtf8("\xe6\x9d\xb1\xe4\xba\xac\xe3\x82\xbb\xe3\x83\xbc\xe3\x83\xab \xf0\x9f\x8e\x89 \xe3\x82\xbb\xe3\x83\xbc\xe3\x83\xab");
  const QString seru = QString::fromUtf8("\xe3\x82\xbb\xe3\x83\xbc\xe3\x83\xab");
  CHECK(spans(patchy::ui::find_text_matches(cjk, seru, any)) == (Spans{{2, 3}, {9, 3}}));
  // Whole words: the first one is the tail of a longer run of letters, the second stands alone.
  CHECK(spans(patchy::ui::find_text_matches(cjk, seru, words)) == (Spans{{9, 3}}));
  CHECK(spans(patchy::ui::find_text_matches(cjk, QString::fromUtf8("\xf0\x9f\x8e\x89"), any)) == (Spans{{6, 2}}));

  // A paragraph break compares equal however either side spells it.
  const QString breaks = QStringLiteral("one") + QChar(0x2029) + QStringLiteral("two\nthree");
  CHECK(spans(patchy::ui::find_text_matches(breaks, QStringLiteral("one\ntwo"), any)) == (Spans{{0, 7}}));
  CHECK(spans(patchy::ui::find_text_matches(breaks, QStringLiteral("two\r\nthree"), any)) == (Spans{{4, 9}}));
}

QTextCharFormat format_at(const QTextDocument& document, int position) {
  QTextCursor cursor(const_cast<QTextDocument*>(&document));
  cursor.setPosition(position + 1);
  return cursor.charFormat();
}

// The replace: a replacement takes the format of the first character it replaces, the runs
// around every match keep theirs, and paragraph formats are left alone.
void ui_replace_text_matches_keeps_run_formatting() {
  constexpr int kCustomProperty = QTextFormat::UserProperty + 77;
  QTextDocument document;
  QTextCursor cursor(&document);
  QTextCharFormat plain;
  plain.setFontPointSize(12.0);
  plain.setForeground(QColor(10, 20, 30));
  QTextCharFormat bold = plain;
  bold.setFontWeight(QFont::Bold);
  bold.setForeground(QColor(200, 0, 0));
  bold.setProperty(kCustomProperty, 41.5);
  QTextCharFormat italic = plain;
  italic.setFontItalic(true);
  QTextBlockFormat centered;
  centered.setAlignment(Qt::AlignHCenter);
  centered.setLeftMargin(17.0);

  // "cat and CATalog cat" with "CAT" bold, then a centered paragraph "one cat" + "s two" where
  // the match's last letter starts the italic run.
  cursor.insertText(QStringLiteral("cat and "), plain);
  cursor.insertText(QStringLiteral("CAT"), bold);
  cursor.insertText(QStringLiteral("alog cat"), plain);
  cursor.insertBlock(centered, plain);
  cursor.insertText(QStringLiteral("one ca"), plain);
  cursor.insertText(QStringLiteral("ts two"), italic);
  CHECK(document.toPlainText() == QStringLiteral("cat and CATalog cat\none cats two"));

  // Four matches: two in plain text, one that is the bold run, one across two runs.
  CHECK(patchy::ui::replace_text_matches(document, QStringLiteral("cat"), QStringLiteral("horse"), {}) == 4);
  CHECK(document.toPlainText() == QStringLiteral("horse and horsealog horse\none horses two"));
  CHECK(document.blockCount() == 2);
  // The first run's replacement is plain; " and " is untouched.
  CHECK(format_at(document, 0) == plain);
  CHECK(format_at(document, 4) == plain);
  CHECK(format_at(document, 6) == plain);
  // The bold match's replacement is bold all the way, custom property included; "alog" is plain.
  for (int position = 10; position < 15; ++position) {
    CHECK(format_at(document, position).fontWeight() == QFont::Bold);
    CHECK(format_at(document, position).foreground().color() == QColor(200, 0, 0));
    CHECK(format_at(document, position).property(kCustomProperty).toDouble() == 41.5);
  }
  CHECK(format_at(document, 15) == plain);
  // The match across two runs takes the format of its first letter (plain), and the italic run
  // after it stays italic.
  const int second = document.findBlockByNumber(1).position();
  for (int offset = 4; offset < 9; ++offset) {
    CHECK(!format_at(document, second + offset).fontItalic());
  }
  CHECK(format_at(document, second + 9).fontItalic());
  CHECK(format_at(document, second + 13).fontItalic());
  // Paragraph formats are the ones the paragraphs had.
  CHECK(document.findBlockByNumber(1).blockFormat().alignment() == Qt::AlignHCenter);
  CHECK(document.findBlockByNumber(1).blockFormat().leftMargin() == 17.0);
  CHECK(document.findBlockByNumber(0).blockFormat().alignment() != Qt::AlignHCenter);
  // One step of the document's undo takes all four back.
  document.undo();
  CHECK(document.toPlainText() == QStringLiteral("cat and CATalog cat\none cats two"));
  document.redo();

  // Whole words and case narrow the matches; an empty replacement deletes them.
  TextFindOptions words;
  words.whole_words = true;
  CHECK(patchy::ui::replace_text_matches(document, QStringLiteral("horse"), QString(), words) == 2);
  CHECK(document.toPlainText() == QStringLiteral(" and horsealog \none horses two"));
  TextFindOptions match_case;
  match_case.match_case = true;
  CHECK(patchy::ui::replace_text_matches(document, QStringLiteral("HORSE"), QStringLiteral("x"), match_case) == 0);
  CHECK(patchy::ui::replace_text_matches(document, QStringLiteral("HORSE"), QStringLiteral("x"), {}) == 2);
  CHECK(document.toPlainText() == QStringLiteral(" and xalog \none xs two"));
  CHECK(format_at(document, 5).fontWeight() == QFont::Bold);
  CHECK(patchy::ui::replace_text_matches(document, QStringLiteral("nothing here"), QStringLiteral("x"), {}) == 0);
}

// doc.findText and doc.replaceText: counts, the runs of a mixed layer, a locked layer, the
// layers option, text outside ASCII, a PSD round trip, and one undo entry for the run.
void ui_script_replace_text_keeps_runs_and_skips_locked_layers() {
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  build_find_document(window);
  const auto path = artifact_file("issue804-script-replace.psd");

  run_script(window, QStringLiteral(R"JS(
    var d = app.activeDocument;
    var mixed = d.findLayer('Mixed'), body = d.findLayer('Body'), locked = d.findLayer('Locked');
    var found = d.findText('sale');
    check(found.matches === 5 && found.layers === 3, 'count ' + JSON.stringify(found));
    check(found.lockedMatches === 1 && found.lockedLayers === 1, 'locked count ' + JSON.stringify(found));
    check(d.findText('sale', {matchCase: true}).matches === 3, 'match case');
    check(d.findText('sale', {wholeWords: true, layers: [body]}).matches === 2, 'layers option');
    check(d.findText('nothing like this').matches === 0, 'no match');
    reject(function () { d.findText(''); });
    reject(function () { d.findText('sale', {wholeWord: true}); });
    reject(function () { d.replaceText('sale', 'x', {layers: []}); });

    var before = mixed.textRuns;
    check(before.length === 3 && before[1].bold && before[1].size === 54, 'runs before ' + JSON.stringify(before));
    var changed = d.replaceText('sale', 'offer');
    check(changed.replaced === 5 && changed.layers === 3 && changed.lockedLayers === 1, JSON.stringify(changed));
    check(d.findLayer('Title').text === 'Summer offer', d.findLayer('Title').text);
    check(body.text === 'The offer ends Friday. Every offer item is final.', body.text);
    check(locked.text === 'Sale terms apply', 'locked layer changed');
    var runs = mixed.textRuns;
    check(mixed.text === 'Big offer on offer now', mixed.text);
    check(runs.length === 3, 'runs after ' + JSON.stringify(runs));
    check(runs[0].text === 'Big ' && !runs[0].bold && runs[0].size === 36, 'first run');
    check(runs[1].text === 'offer' && runs[1].bold && runs[1].size === 54 && runs[1].color === before[1].color, 'bold run');
    check(runs[2].text === ' on offer now' && !runs[2].bold && runs[2].color === before[2].color, 'last run');

    // Nothing left to replace: no change, and the counts say so.
    var again = d.replaceText('sale', 'offer');
    check(again.replaced === 0 && again.layers === 0 && again.lockedLayers === 1, JSON.stringify(again));
    // Text outside ASCII, an empty replacement, and whole words.
    var greeting = d.addTextLayer('\u041f\u0440\u0438\u0432\u0435\u0442, \u043c\u0438\u0440. \u041f\u0420\u0418\u0412\u0415\u0422!', {font: 'Arial', size: 30, x: 40, y: 460});
    greeting.name = 'Greeting';
    var hello = '\u0417\u0434\u0440\u0430\u0432\u0441\u0442\u0432\u0443\u0439';
    check(d.replaceText('\u043f\u0440\u0438\u0432\u0435\u0442', hello, {layers: [greeting]}).replaced === 2, 'cyrillic');
    check(greeting.text === hello + ', \u043c\u0438\u0440. ' + hello + '!', greeting.text);
    check(d.replaceText('offer ', '', {layers: [body]}).replaced === 2, 'empty replacement');
    check(body.text === 'The ends Friday. Every item is final.', body.text);
    d.exportAs(')JS") + path +
                                               QStringLiteral(R"JS(');
    var reopened = app.open(')JS") + path +
                                               QStringLiteral(R"JS(');
    var saved = reopened.findLayer('Mixed').textRuns;
    check(reopened.findLayer('Mixed').text === 'Big offer on offer now', 'saved text');
    check(saved.length === 3 && saved[1].text === 'offer' && saved[1].bold && saved[1].size === 54, JSON.stringify(saved));
    check(reopened.findLayer('Greeting').text === greeting.text, 'saved cyrillic');
    reopened.close();
    check(app.activeDocument && app.activeDocument.id === d.id, 'the edited document is active again');
  )JS"));
  // A replace is part of the run's one undo entry, and undoing it brings every layer's text back.
  auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  run_script(window, QStringLiteral(R"JS(
    var changed = app.activeDocument.replaceText('offer', 'deal');
    check(changed.replaced === 3 && changed.layers === 2, JSON.stringify(changed));
  )JS"));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(layer_text(window, "Title") == QStringLiteral("Summer deal"));
  CHECK(layer_text(window, "Mixed") == QStringLiteral("Big deal on deal now"));
  MainWindowTestAccess::undo(window);
  patchy::test::ui::process_events_for(100);
  CHECK(layer_text(window, "Title") == QStringLiteral("Summer offer"));
  CHECK(layer_text(window, "Mixed") == QStringLiteral("Big offer on offer now"));
  // With nothing to replace there is no undo entry.
  depth = MainWindowTestAccess::active_session_undo_depth(window);
  run_script(window, QStringLiteral("check(app.activeDocument.replaceText('no such words', 'x').replaced === 0);"));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
}

struct DialogWidgets {
  FindReplaceTextDialog* dialog{nullptr};
  QLineEdit* find{nullptr};
  QLineEdit* replace{nullptr};
  QCheckBox* match_case{nullptr};
  QCheckBox* whole_words{nullptr};
  QComboBox* scope{nullptr};
  QLabel* status{nullptr};
  QPushButton* next{nullptr};
  QPushButton* previous{nullptr};
  QPushButton* replace_one{nullptr};
  QPushButton* replace_all{nullptr};

  [[nodiscard]] bool complete() const {
    return dialog != nullptr && find != nullptr && replace != nullptr && match_case != nullptr &&
           whole_words != nullptr && scope != nullptr && status != nullptr && next != nullptr &&
           previous != nullptr && replace_one != nullptr && replace_all != nullptr;
  }
};

DialogWidgets find_dialog_widgets(MainWindow& window) {
  DialogWidgets widgets;
  widgets.dialog = window.findChild<FindReplaceTextDialog*>(QStringLiteral("findReplaceTextDialog"));
  if (widgets.dialog == nullptr) {
    return widgets;
  }
  widgets.find = widgets.dialog->findChild<QLineEdit*>(QStringLiteral("findReplaceFindEdit"));
  widgets.replace = widgets.dialog->findChild<QLineEdit*>(QStringLiteral("findReplaceReplaceEdit"));
  widgets.match_case = widgets.dialog->findChild<QCheckBox*>(QStringLiteral("findReplaceMatchCase"));
  widgets.whole_words = widgets.dialog->findChild<QCheckBox*>(QStringLiteral("findReplaceWholeWords"));
  widgets.scope = widgets.dialog->findChild<QComboBox*>(QStringLiteral("findReplaceScopeCombo"));
  widgets.status = widgets.dialog->findChild<QLabel*>(QStringLiteral("findReplaceStatusLabel"));
  widgets.next = widgets.dialog->findChild<QPushButton*>(QStringLiteral("findReplaceFindNextButton"));
  widgets.previous = widgets.dialog->findChild<QPushButton*>(QStringLiteral("findReplaceFindPreviousButton"));
  widgets.replace_one = widgets.dialog->findChild<QPushButton*>(QStringLiteral("findReplaceReplaceButton"));
  widgets.replace_all = widgets.dialog->findChild<QPushButton*>(QStringLiteral("findReplaceReplaceAllButton"));
  return widgets;
}

// What the open session has selected, and on which layer.
struct SessionSelection {
  QString layer;
  QString text;
  int start{-1};
};

SessionSelection session_selection(MainWindow& window) {
  SessionSelection selection;
  auto* editor = open_text_editor(window);
  if (editor == nullptr) {
    return selection;
  }
  const auto id = static_cast<patchy::LayerId>(editor->property("patchy.editingLayerId").toULongLong());
  if (const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id); layer != nullptr) {
    selection.layer = QString::fromStdString(layer->name());
  }
  selection.text = editor->textCursor().selectedText();
  selection.start = editor->textCursor().selectionStart();
  return selection;
}

// Runs `drive` against the open window; the window is closed when it returns.
void with_find_dialog(MainWindow& window, const std::function<void(DialogWidgets&)>& drive) {
  bool drove = false;
  QTimer::singleShot(0, patchy::test::ui::guarded([&] {
    auto widgets = find_dialog_widgets(window);
    CHECK(widgets.complete());
    if (widgets.complete()) {
      drive(widgets);
      drove = true;
    }
    if (widgets.dialog != nullptr) {
      widgets.dialog->reject();
    }
  }));
  auto* action = patchy::test::ui::require_action(window, "editFindReplaceTextAction");
  CHECK(action != nullptr && action->isEnabled());
  if (action != nullptr) {
    action->trigger();
  }
  QApplication::processEvents();
  CHECK(drove);
}

// Find Next and Find Previous select each match in a Type session, layer after layer in Layers
// panel order, wrap around, and never open the locked layer.
void ui_find_replace_text_find_next_selects_matches_across_layers() {
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  build_find_document(window);
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  auto* action = patchy::test::ui::require_action(window, "editFindReplaceTextAction");
  CHECK(action != nullptr && action->shortcut().isEmpty());

  with_find_dialog(window, [&](DialogWidgets& widgets) {
    CHECK(!widgets.next->isEnabled() && !widgets.replace_all->isEnabled());
    widgets.find->setText(QStringLiteral("sale"));
    CHECK(widgets.next->isEnabled() && widgets.next->isDefault());

    // Layers panel order is Locked, Mixed, Body, Title; the locked layer is passed over.
    const std::vector<std::pair<QString, int>> expected = {
        {QStringLiteral("Mixed"), 4},  {QStringLiteral("Mixed"), 12}, {QStringLiteral("Body"), 4},
        {QStringLiteral("Body"), 28},  {QStringLiteral("Title"), 7},  {QStringLiteral("Mixed"), 4},
    };
    for (const auto& [layer, start] : expected) {
      widgets.next->click();
      patchy::test::ui::process_events_for(60);
      const auto selection = session_selection(window);
      CHECK(selection.layer == layer);
      CHECK(selection.start == start);
      CHECK(selection.text.compare(QStringLiteral("sale"), Qt::CaseInsensitive) == 0);
      CHECK(!widgets.status->text().isEmpty());
      CHECK(widgets.status->text().contains(layer));
    }
    // The session stays open while the window has the keyboard.
    CHECK(open_text_editor(window) != nullptr);
    patchy::test::ui::process_events_for(250);
    patchy::test::ui::save_widget_artifact("ui_find_replace_text_match_selected", window);
    (void)patchy::test::ui::capture_widget_artifact("ui_find_replace_text_dialog_match", *widgets.dialog);
    // Back again: from Mixed's first match to Title's (the wrap), then Body's last.
    widgets.previous->click();
    patchy::test::ui::process_events_for(60);
    CHECK(session_selection(window).layer == QStringLiteral("Title"));
    widgets.previous->click();
    patchy::test::ui::process_events_for(60);
    CHECK(session_selection(window).layer == QStringLiteral("Body"));
    CHECK(session_selection(window).start == 28);

    // Match case and whole words narrow the search.
    widgets.match_case->setChecked(true);
    widgets.find->setText(QStringLiteral("SALE"));
    widgets.next->click();
    patchy::test::ui::process_events_for(60);
    CHECK(session_selection(window).layer == QStringLiteral("Mixed"));
    CHECK(session_selection(window).text == QStringLiteral("SALE"));
    widgets.next->click();
    patchy::test::ui::process_events_for(60);
    CHECK(session_selection(window).layer == QStringLiteral("Mixed"));
    CHECK(session_selection(window).start == 4);
    widgets.match_case->setChecked(false);

    // Only the locked layer holds this word: nothing is selected, and the line says why.
    widgets.find->setText(QStringLiteral("terms"));
    widgets.next->click();
    patchy::test::ui::process_events_for(60);
    CHECK(widgets.status->text().contains(QStringLiteral("locked")));
    widgets.find->setText(QStringLiteral("no such words"));
    widgets.next->click();
    patchy::test::ui::process_events_for(60);
    CHECK(widgets.status->text() == QStringLiteral("No matches found."));
  });
  // Stepping through matches changed nothing: the sessions the search passed through were
  // dropped, not applied, so there is no history step. The last one is still open.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  auto* last_session = open_text_editor(window);
  CHECK(last_session != nullptr);
  if (last_session != nullptr) {
    // Esc cancels in the suite (the "Use Esc to commit text" preference is off there).
    patchy::test::ui::send_key(*last_session, Qt::Key_Escape);
    patchy::test::ui::process_events_for(100);
  }
  CHECK(open_text_editor(window) == nullptr);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(layer_text(window, "Mixed") == QStringLiteral("Big SALE on sale now"));
}

// Replace changes the selected match and moves on; Replace All changes the rest in one undo
// step and its line counts the matches, the layers and the locked layer it left alone.
void ui_find_replace_text_replace_and_replace_all_report_counts() {
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  build_find_document(window);
  auto& document = MainWindowTestAccess::document(window);
  const auto* mixed = find_named(std::as_const(document).layers(), "Mixed");
  const auto* body = find_named(std::as_const(document).layers(), "Body");
  CHECK(mixed != nullptr && body != nullptr);
  if (mixed == nullptr || body == nullptr) {
    return;
  }
  const auto mixed_runs_before = mixed->metadata().at(patchy::kLayerMetadataTextRuns);
  const auto body_id = body->id();  // an undo replaces the document, and the pointers with it
  std::size_t depth_before_all = 0;

  with_find_dialog(window, [&](DialogWidgets& widgets) {
    widgets.find->setText(QStringLiteral("sale"));
    widgets.replace->setText(QStringLiteral("deal"));
    // With no match selected, Replace only finds the first one.
    widgets.replace_one->click();
    patchy::test::ui::process_events_for(60);
    CHECK(session_selection(window).layer == QStringLiteral("Mixed"));
    CHECK(session_selection(window).start == 4);
    CHECK(layer_text(window, "Mixed") == QStringLiteral("Big SALE on sale now"));
    // Now it replaces that match (the bold red word) and selects the next.
    widgets.replace_one->click();
    patchy::test::ui::process_events_for(60);
    auto* editor = open_text_editor(window);
    CHECK(editor != nullptr);
    if (editor != nullptr) {
      CHECK(editor->toPlainText() == QStringLiteral("Big deal on sale now"));
      QTextCursor probe(editor->document());
      probe.setPosition(5);
      CHECK(probe.charFormat().fontWeight() == QFont::Bold);
      probe.setPosition(2);
      CHECK(probe.charFormat().fontWeight() != QFont::Bold);
    }
    CHECK(session_selection(window).start == 12);

    // Replace All commits the session (its own Type step) and changes every other match as one.
    depth_before_all = MainWindowTestAccess::active_session_undo_depth(window);
    widgets.replace_all->click();
    patchy::test::ui::process_events_for(100);
    CHECK(open_text_editor(window) == nullptr);
    CHECK(widgets.status->text() ==
          // English shows a count message as written.
          QStringLiteral("Replaced 4 match(es). 3 text layer(s) changed. 1 locked layer(s) with matches skipped."));
    (void)patchy::test::ui::capture_widget_artifact("ui_find_replace_text_replace_all", *widgets.dialog);
    widgets.replace_all->click();
    patchy::test::ui::process_events_for(100);
    CHECK(widgets.status->text() == QStringLiteral("No matches found. 1 locked layer(s) with matches skipped."));
  });
  CHECK(layer_text(window, "Title") == QStringLiteral("Summer deal"));
  CHECK(layer_text(window, "Body") == QStringLiteral("The deal ends Friday. Every deal item is final."));
  CHECK(layer_text(window, "Mixed") == QStringLiteral("Big deal on deal now"));
  CHECK(layer_text(window, "Locked") == QStringLiteral("Sale terms apply"));
  // The session's commit, then Replace All: two steps, and the second Replace All added none.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before_all + 2);
  // The mixed layer still has its three runs, the middle one bold.
  const auto* mixed_after = find_named(std::as_const(document).layers(), "Mixed");
  CHECK(mixed_after != nullptr);
  if (mixed_after != nullptr) {
    const auto runs = QString::fromStdString(mixed_after->metadata().at(patchy::kLayerMetadataTextRuns));
    const auto before = QString::fromStdString(mixed_runs_before);
    CHECK(runs.count(QLatin1Char('\n')) == before.count(QLatin1Char('\n')));
  }
  // One undo takes Replace All back in every layer; the next takes the single Replace back.
  MainWindowTestAccess::undo(window);
  patchy::test::ui::process_events_for(100);
  CHECK(layer_text(window, "Title") == QStringLiteral("Summer Sale"));
  CHECK(layer_text(window, "Body") == QStringLiteral("The sale ends Friday. Every sale item is final."));
  CHECK(layer_text(window, "Mixed") == QStringLiteral("Big deal on sale now"));
  MainWindowTestAccess::undo(window);
  patchy::test::ui::process_events_for(100);
  CHECK(layer_text(window, "Mixed") == QStringLiteral("Big SALE on sale now"));

  // "Selected layers" searches only what is selected in the Layers panel.
  MainWindowTestAccess::select_layers(window, {body_id}, body_id);
  with_find_dialog(window, [&](DialogWidgets& widgets) {
    widgets.find->setText(QStringLiteral("sale"));
    widgets.replace->setText(QStringLiteral("deal"));
    widgets.scope->setCurrentIndex(1);
    widgets.whole_words->setChecked(true);
    widgets.replace_all->click();
    patchy::test::ui::process_events_for(100);
    CHECK(widgets.status->text() == QStringLiteral("Replaced 2 match(es)."));
  });
  CHECK(layer_text(window, "Body") == QStringLiteral("The deal ends Friday. Every deal item is final."));
  CHECK(layer_text(window, "Title") == QStringLiteral("Summer Sale"));
}

// The review file for GitHub issue 804: saved as test-artifacts/issue804-find-replace-text.psd.
void ui_find_replace_text_review_file() {
  MainWindow window;
  patchy::test::ui::show_window_empty(window);
  build_find_document(window);
  patchy::test::ui::ensure_artifact_dir();
  const auto path = std::filesystem::path("test-artifacts") / "issue804-find-replace-text.psd";
  patchy::psd::DocumentIo::write_layered_rgb8_file(std::as_const(MainWindowTestAccess::document(window)), path);
  CHECK(std::filesystem::exists(path));
}

}  // namespace

std::vector<patchy::test::TestCase> text_find_replace_tests() {
  return {
      {"ui_find_text_matches_case_words_and_unicode", ui_find_text_matches_case_words_and_unicode},
      {"ui_replace_text_matches_keeps_run_formatting", ui_replace_text_matches_keeps_run_formatting},
      {"ui_script_replace_text_keeps_runs_and_skips_locked_layers",
       ui_script_replace_text_keeps_runs_and_skips_locked_layers},
      {"ui_find_replace_text_find_next_selects_matches_across_layers",
       ui_find_replace_text_find_next_selects_matches_across_layers},
      {"ui_find_replace_text_replace_and_replace_all_report_counts",
       ui_find_replace_text_replace_and_replace_all_report_counts},
      {"ui_find_replace_text_review_file", ui_find_replace_text_review_file},
  };
}
