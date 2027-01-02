// The keys that format text while it is being edited (GitHub issues 897 and 898,
// docs/text-edit-keys.md), Ctrl+Enter on a text layer, and manual kerning as it is drawn
// (docs/text-render-calibration-kerning.md): checked against Photoshop's own pixels, and the same
// in every kind of text.
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/main_window.hpp"
#include "ui/text_document.hpp"
#include "ui/text_edit_keys.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_path_layout.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QKeyEvent>
#include <QListWidget>
#include <QStatusBar>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextLayout>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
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
using patchy::ui::TextEditKey;
using patchy::ui::TextKeyPlatform;

constexpr auto kCtrl = Qt::ControlModifier;
constexpr auto kCtrlShift = Qt::ControlModifier | Qt::ShiftModifier;
#ifdef Q_OS_MACOS
constexpr auto kSpacing = Qt::ControlModifier | Qt::AltModifier;
constexpr auto kLeading = Qt::ControlModifier | Qt::AltModifier;
constexpr auto kTrackingZero = Qt::MetaModifier | Qt::ShiftModifier;
#else
constexpr Qt::KeyboardModifiers kSpacing = Qt::AltModifier;
constexpr Qt::KeyboardModifiers kLeading = Qt::ControlModifier;
constexpr auto kTrackingZero = Qt::ControlModifier | Qt::ShiftModifier;
#endif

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
    CHECK(wrong.empty());
  }
};

// A run of the text, in document pixels; `kept` is the last column of the stored runs.
struct Run {
  int length{0};
  double size{40.0};
  double tracking{0.0};
  double leading{0.0};  // 0 is automatic
  std::string kept{"-"};

  [[nodiscard]] std::string text() const {
    const auto number = [](double value) { return QString::number(value, 'f', 2).toStdString(); };
    return std::to_string(length) + " letters, " + number(size) + " px, tracking " + number(tracking) + ", leading " +
           (leading > 0.0 ? number(leading) : std::string("auto")) + ", " + kept;
  }
  bool operator==(const Run& other) const {
    return length == other.length && std::abs(size - other.size) < 0.01 && std::abs(tracking - other.tracking) < 0.01 &&
           std::abs(leading - other.leading) < 0.01 && kept == other.kept;
  }
};

std::string text_of(const std::vector<Run>& runs) {
  std::string out;
  for (const auto& run : runs) {
    out += (out.empty() ? "" : " | ") + run.text();
  }
  return out;
}

std::string stored_runs(const std::vector<Run>& runs) {
  auto text = QStringLiteral("v9");
  int start = 0;
  for (const auto& run : runs) {
    text += QStringLiteral("\n%1\t%2\t%3\t0\t0\t#1040c0\tCarlito\t%4\t%5\t1\t1\t0\t\t0\t0\t0\t%6")
                .arg(start)
                .arg(run.length)
                .arg(run.size)
                .arg(run.leading > 0.0 ? QString::number(run.leading) : QStringLiteral("auto"))
                .arg(run.tracking)
                .arg(QString::fromStdString(run.kept));
    start += run.length;
  }
  return text.toStdString();
}

void register_carlito() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    for (const auto* file : {"carlito/Carlito-Regular.ttf", "carlito/Carlito-Bold.ttf", "carlito/Carlito-Italic.ttf",
                             "carlito/Carlito-BoldItalic.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/") +
                                              QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
}

// One text layer, "Title", in a 72 ppi document at 100%: a point is a pixel.
struct Scene {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};

  Scene(const QString& text, const std::vector<Run>& runs, bool vertical = false) {
    register_carlito();
    show_window(window);
    window.resize(1200, 860);
    CHECK(run_script(window, QStringLiteral("const d = app.newDocument(720, 480, {name: 'Keys'});\n"
                                            "d.addTextLayer('%1', {font: 'Carlito', size: 40, x: 300, y: 110,"
                                            " color: '#1040c0', orientation: '%2'}).name = 'Title';")
                                 .arg(QString(text).replace(QLatin1Char('\n'), QStringLiteral("\\n")),
                                      vertical ? QStringLiteral("vertical") : QStringLiteral("horizontal"))));
    document().print_settings().horizontal_ppi = 72.0;
    document().print_settings().vertical_ppi = 72.0;
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    auto* title = document().find_layer(layer().id());
    title->metadata()[patchy::kLayerMetadataTextRuns] = stored_runs(runs);
    document().set_active_layer(title->id());
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
    MainWindowTestAccess::mark_active_session_saved(window);
    settle();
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
    CHECK(editor() != nullptr);
    return editor();
  }

  void select(int from, int to) {
    auto cursor = editor()->textCursor();
    cursor.setPosition(from);
    cursor.setPosition(to, QTextCursor::KeepAnchor);
    editor()->setTextCursor(cursor);
    settle();
  }

  // Through the shortcut override, as a real key goes, and with the text a real key has: Windows
  // and QTest both give Ctrl+Alt+Shift+A an "A".
  void press(QWidget& widget, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QTest::keyClick(&widget, static_cast<Qt::Key>(key), modifiers);
    settle();
  }
  void press(int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) { press(*editor(), key, modifiers); }
  void undo() { press(Qt::Key_Z, kCtrl); }

  // The session's runs, joined where they agree.
  [[nodiscard]] std::vector<Run> runs() const {
    std::vector<Run> out;
    const auto zoom = canvas->zoom();
    for (auto block = editor()->document()->begin(); block.isValid(); block = block.next()) {
      for (auto part = block.begin(); !part.atEnd(); ++part) {
        const auto format = part.fragment().charFormat();
        const auto exact = format.property(patchy::ui::kTextExactSizeFormatProperty).toDouble();
        Run run;
        run.length = part.fragment().length();
        run.size = (exact > 0.0 ? exact : static_cast<double>(format.font().pixelSize())) / zoom;
        run.tracking = format.property(patchy::ui::kTextTrackingFormatProperty).toDouble();
        run.leading = format.property(patchy::ui::kTextAutoLeadingFormatProperty).toBool()
                          ? 0.0
                          : format.property(patchy::ui::kTextLeadingFormatProperty).toDouble() / zoom;
        patchy::psd::PsdTextStyleRun style;
        const auto styles = patchy::ui::text_character_styles_from_format(format);
        style.font_caps = styles.caps;
        style.underline = styles.underline;
        style.kerning_mode = styles.kerning_mode;
        style.kerning = styles.kerning;
        run.kept = patchy::psd::serialize_text_run_character_styles(style);
        auto joined = run;
        if (!out.empty()) {
          joined.length = out.back().length;
        }
        if (!out.empty() && joined == out.back()) {
          out.back().length += run.length;
        } else {
          out.push_back(run);
        }
      }
    }
    return out;
  }

  [[nodiscard]] QString message() const { return window.statusBar()->currentMessage(); }

  void commit() {
    send_key_press(*editor(), Qt::Key_Return, Qt::ControlModifier);
    (void)wait_for_text_editor_closed(*canvas, 3000);
    settle();
    CHECK(editor() == nullptr);
  }
};

QKeyEvent key_event(int key, Qt::KeyboardModifiers modifiers, const QString& text = QString(), quint32 native_key = 0,
                    quint32 scan_code = 0) {
  return QKeyEvent(QEvent::KeyPress, key, modifiers, scan_code, native_key, 0, text);
}

// What every key does on every platform, without a window.
void ui_text_edit_keys_by_platform() {
  Findings findings;
  const auto name = [](const std::optional<TextEditKey>& key) {
    return key.has_value() ? std::to_string(static_cast<int>(*key)) : std::string("nothing");
  };
  const auto expect = [&](const std::string& what, const QKeyEvent& event, bool selection, bool vertical,
                          TextKeyPlatform platform, std::optional<TextEditKey> wanted) {
    const auto found = patchy::ui::text_edit_key(event, selection, vertical, platform);
    findings.expect(found == wanted, what + ": " + name(found) + ", not " + name(wanted));
  };
  const auto kCtrlAlt = Qt::ControlModifier | Qt::AltModifier;
  const auto kCtrlAltShift = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
  const auto kMetaShift = Qt::MetaModifier | Qt::ShiftModifier;
  for (const auto platform : {TextKeyPlatform::Windows, TextKeyPlatform::MacOS, TextKeyPlatform::Other}) {
    const bool mac = platform == TextKeyPlatform::MacOS;
    const auto on = std::string(" on platform ") + std::to_string(static_cast<int>(platform));
    for (const bool selection : {false, true}) {
      for (const auto& [key, wanted] : std::initializer_list<std::pair<int, TextEditKey>>{
               {Qt::Key_L, TextEditKey::AlignLeft}, {Qt::Key_C, TextEditKey::AlignCenter},
               {Qt::Key_R, TextEditKey::AlignRight}, {Qt::Key_J, TextEditKey::Justify},
               {Qt::Key_F, TextEditKey::JustifyAll}, {Qt::Key_B, TextEditKey::Bold},
               {Qt::Key_I, TextEditKey::Italic}, {Qt::Key_U, TextEditKey::Underline},
               {Qt::Key_H, TextEditKey::SmallCaps}, {Qt::Key_K, TextEditKey::AllCaps}}) {
        const auto letter = std::string(1, static_cast<char>(key)) + on;
        expect("Ctrl+Shift+" + letter, key_event(key, kCtrlShift), selection, false, platform, wanted);
        expect("Ctrl+" + letter, key_event(key, kCtrl), selection, false, platform, std::nullopt);
        expect("Shift+" + letter, key_event(key, Qt::ShiftModifier), selection, false, platform, std::nullopt);
      }
      expect("Ctrl+Alt+Shift+H" + on, key_event(Qt::Key_H, kCtrlAltShift), selection, false, platform, std::nullopt);
      expect("auto leading" + on, key_event(Qt::Key_A, kCtrlAltShift), selection, false, platform,
             TextEditKey::AutoLeading);
      // Command+Shift+Q logs a Mac's user out.
      expect("Ctrl+Shift+Q" + on, key_event(Qt::Key_Q, kCtrlShift), selection, false, platform,
             mac ? std::nullopt : std::optional(TextEditKey::TrackingZero));
      expect("Meta+Shift+Q" + on, key_event(Qt::Key_Q, kMetaShift), selection, false, platform,
             mac ? std::optional(TextEditKey::TrackingZero) : std::nullopt);

      // Kerning and tracking. Option+arrow without a selection is a Mac's word step.
      const auto spacing_alone = mac && !selection ? std::nullopt : std::optional(TextEditKey::SpacingDown);
      expect("Alt+Left" + on, key_event(Qt::Key_Left, Qt::AltModifier), selection, false, platform, spacing_alone);
      expect("Alt+keypad Left" + on, key_event(Qt::Key_Left, Qt::AltModifier | Qt::KeypadModifier), selection, false,
             platform, spacing_alone);
      expect("Ctrl+Alt+Right" + on, key_event(Qt::Key_Right, kCtrlAlt), selection, false, platform,
             mac ? std::optional(TextEditKey::SpacingUp) : std::nullopt);
      expect("Alt+Shift+Left" + on, key_event(Qt::Key_Left, Qt::AltModifier | Qt::ShiftModifier), selection, false,
             platform, std::nullopt);
      expect("Alt+Up" + on, key_event(Qt::Key_Up, Qt::AltModifier), selection, false, platform, std::nullopt);
      // Leading. Command+Up goes to the start of the text on a Mac.
      const auto leading_modifiers = mac ? Qt::KeyboardModifiers(kCtrlAlt) : Qt::KeyboardModifiers(kCtrl);
      expect("leading up" + on, key_event(Qt::Key_Up, leading_modifiers), selection, false, platform,
             TextEditKey::LeadingDown);
      expect("leading down" + on, key_event(Qt::Key_Down, leading_modifiers), selection, false, platform,
             TextEditKey::LeadingUp);
      if (mac) {
        expect("Ctrl+Up" + on, key_event(Qt::Key_Up, kCtrl), selection, false, platform, std::nullopt);
      }
      expect("Ctrl+Left" + on, key_event(Qt::Key_Left, kCtrl), selection, false, platform, std::nullopt);
      // In columns the same keys are turned with the text.
      const auto along = mac ? Qt::KeyboardModifiers(kCtrlAlt) : Qt::KeyboardModifiers(Qt::AltModifier);
      expect("vertical, up" + on, key_event(Qt::Key_Up, along), selection, true, platform, TextEditKey::SpacingDown);
      expect("vertical, down" + on, key_event(Qt::Key_Down, along), selection, true, platform, TextEditKey::SpacingUp);
      expect("vertical, right" + on, key_event(Qt::Key_Right, leading_modifiers), selection, true, platform,
             TextEditKey::LeadingDown);
      expect("vertical, left" + on, key_event(Qt::Key_Left, leading_modifiers), selection, true, platform,
             TextEditKey::LeadingUp);

      // < and > wherever a layout has them: on the US keys, on one key beside Shift (German), typed
      // without Shift (French <), or the US keys on a layout that types something else there.
      const quint32 period_key = platform == TextKeyPlatform::Windows ? 0xBEU : mac ? 0x2FU : 0U;
      const quint32 comma_key = platform == TextKeyPlatform::Windows ? 0xBCU : mac ? 0x2BU : 0U;
      expect("Ctrl+Shift+>" + on, key_event(Qt::Key_Greater, kCtrlShift), selection, false, platform,
             TextEditKey::SizeUp);
      expect("Ctrl+Shift+<" + on, key_event(Qt::Key_Less, kCtrlShift), selection, false, platform,
             TextEditKey::SizeDown);
      expect("Ctrl+<" + on, key_event(Qt::Key_Less, kCtrl), selection, false, platform, TextEditKey::SizeDown);
      expect("Ctrl+Shift+." + on, key_event(Qt::Key_Period, kCtrlShift), selection, false, platform,
             TextEditKey::SizeUp);
      expect("Ctrl+Shift+," + on, key_event(Qt::Key_Comma, kCtrlShift), selection, false, platform,
             TextEditKey::SizeDown);
      expect("Ctrl+." + on, key_event(Qt::Key_Period, kCtrl), selection, false, platform, std::nullopt);
      expect("the US period key" + on, key_event(Qt::Key_Colon, kCtrlShift, QString(), period_key, 60U), selection,
             false, platform, TextEditKey::SizeUp);
      expect("the US comma key" + on, key_event(Qt::Key_Semicolon, kCtrlShift, QString(), comma_key, 59U), selection,
             false, platform, TextEditKey::SizeDown);
    }
  }
  // AltGr+Shift+A on a Polish keyboard types a letter of its own. On a US keyboard the same keys come
  // with the key's letter, which replaced the selected text with an "A".
  for (const auto platform : {TextKeyPlatform::Windows, TextKeyPlatform::Other}) {
    expect("AltGr+Shift+A", key_event(Qt::Key_A, kCtrlAltShift, QString(QChar(0x0104))), false, false, platform,
           std::nullopt);
    expect("Ctrl+Alt+Shift+A with its letter", key_event(Qt::Key_A, kCtrlAltShift, QStringLiteral("A")), true, false,
           platform, TextEditKey::AutoLeading);
  }
  expect("Option+Command+Shift+A with its letter", key_event(Qt::Key_A, kCtrlAltShift, QString(QChar(0x00C5))), false,
         false, TextKeyPlatform::MacOS, TextEditKey::AutoLeading);
  // A Russian keyboard: Windows names the key by its Latin letter.
  expect("Ctrl+Shift+L on a Russian keyboard", key_event(0x0414, kCtrlShift, QString(), 'L'), false, false,
         TextKeyPlatform::Windows, TextEditKey::AlignLeft);
  findings.finish();
}

// Each key with letters of two sizes, trackings and leadings selected: every run moves from its own
// value, one press is one undo step, and letters outside the selection stay.
void ui_text_edit_keys_step_each_selected_run_from_its_own_value() {
  Findings findings;
  const std::vector<Run> before = {{2, 40.0, 0.0, 50.0}, {4, 40.0, 10.0, 50.0}, {6, 60.0, 50.0, 70.0}};
  struct Case {
    const char* name;
    int key;
    Qt::KeyboardModifiers modifiers;
    std::function<void(Run&)> change;
  };
  const std::vector<Case> cases = {
      {"tracking down", Qt::Key_Left, kSpacing, [](Run& run) { run.tracking -= 20.0; }},
      {"tracking up", Qt::Key_Right, kSpacing, [](Run& run) { run.tracking += 20.0; }},
      {"tracking 0", Qt::Key_Q, kTrackingZero, [](Run& run) { run.tracking = 0.0; }},
      {"size up", Qt::Key_Greater, kCtrlShift, [](Run& run) { run.size += 2.0; }},
      {"size down", Qt::Key_Less, kCtrlShift, [](Run& run) { run.size -= 2.0; }},
      {"leading up", Qt::Key_Down, kLeading, [](Run& run) { run.leading += 2.0; }},
      {"leading down", Qt::Key_Up, kLeading, [](Run& run) { run.leading -= 2.0; }},
      {"auto leading", Qt::Key_A, kCtrl | Qt::AltModifier | Qt::ShiftModifier, [](Run& run) { run.leading = 0.0; }},
      {"underline", Qt::Key_U, kCtrlShift, [](Run& run) { run.kept = "underline"; }},
      {"small caps", Qt::Key_H, kCtrlShift, [](Run& run) { run.kept = "smallcaps"; }},
      {"all caps", Qt::Key_K, kCtrlShift, [](Run& run) { run.kept = "allcaps"; }},
  };
  for (const auto& item : cases) {
    Scene scene(QStringLiteral("Twelve chars"), before);
    auto* editor = scene.open();
    // The fixed leading needs the layout that has one.
    editor->setProperty("patchy.textLayoutMode", QString::fromLatin1(patchy::kTextLayoutModePhotoshop));
    for (const bool all : {false, true}) {
      const auto what = std::string(item.name) + (all ? ", a caret" : ", a selection");
      const auto start = scene.runs();
      findings.expect(start == before, what + " starts from " + text_of(start));
      if (all) {
        scene.select(3, 3);
      } else {
        scene.select(2, 12);
      }
      const bool alt_arrow = item.modifiers == kSpacing && (item.key == Qt::Key_Left || item.key == Qt::Key_Right);
      if (all && alt_arrow) {
        continue;  // the caret's kerning: ui_text_kerning_keys_move_the_letters_at_the_caret
      }
      scene.press(item.key, item.modifiers);
      auto wanted = before;
      for (std::size_t index = all ? 0U : 1U; index < wanted.size(); ++index) {
        item.change(wanted[index]);
      }
      if (wanted[0] == wanted[1] || (wanted[1].size == wanted[0].size && wanted[1].tracking == wanted[0].tracking &&
                                     wanted[1].leading == wanted[0].leading && wanted[1].kept == wanted[0].kept)) {
        wanted[1].length += wanted[0].length;
        wanted.erase(wanted.begin());
      }
      const auto after = scene.runs();
      findings.expect(after == wanted, what + " gives " + text_of(after) + ", not " + text_of(wanted));
      findings.expect(editor->hasFocus() || !scene.window.isActiveWindow(), what + " takes the focus away");
      scene.undo();
      scene.settle();
      findings.expect(scene.runs() == before, what + " undone gives " + text_of(scene.runs()));
    }
    send_key(*editor, Qt::Key_Escape);
  }
  findings.finish();
}

// The keys without a step: alignment, the faces, and the second press that turns a setting off.
void ui_text_edit_keys_align_and_style() {
  Findings findings;
  Scene scene(QStringLiteral("One line\nAnother"), {{16}});
  auto* editor = scene.open();
  scene.select(0, 0);
  const auto second = [editor] { return editor->document()->lastBlock().blockFormat().alignment(); };
  const auto first = [editor] { return editor->document()->firstBlock().blockFormat().alignment(); };
  const auto second_before = second();
  scene.press(Qt::Key_R, kCtrlShift);
  findings.expect((first() & Qt::AlignRight) != 0, "Ctrl+Shift+R does not align right");
  scene.press(Qt::Key_C, kCtrlShift);
  findings.expect((first() & Qt::AlignHCenter) != 0, "Ctrl+Shift+C does not center");
  findings.expect(second() == second_before, "the caret's paragraph is not the only one aligned");
  scene.press(Qt::Key_L, kCtrlShift);
  findings.expect((first() & (Qt::AlignRight | Qt::AlignHCenter | Qt::AlignJustify)) == 0,
                  "Ctrl+Shift+L does not align left");
  // Text without a box has no edges to justify to: Ctrl+Shift+J keeps the side.
  scene.press(Qt::Key_C, kCtrlShift);
  scene.press(Qt::Key_J, kCtrlShift);
  findings.expect((first() & Qt::AlignHCenter) != 0, "Ctrl+Shift+J moves text without a box");

  const auto font = [editor] {
    auto cursor = editor->textCursor();
    cursor.setPosition(3);
    return cursor.charFormat().font();
  };
  scene.select(0, 8);
  scene.press(Qt::Key_B, kCtrlShift);
  findings.expect(font().bold(), "Ctrl+Shift+B is not bold");
  scene.press(Qt::Key_I, kCtrlShift);
  findings.expect(font().bold() && font().italic(), "Ctrl+Shift+I is not italic");
  scene.press(Qt::Key_B, kCtrl);
  findings.expect(!font().bold() && font().italic(), "Ctrl+B does not take Ctrl+Shift+B back");
  scene.press(Qt::Key_I, kCtrlShift);
  findings.expect(!font().italic(), "Ctrl+Shift+I twice stays italic");
  for (const auto& [key, token] : std::initializer_list<std::pair<int, const char*>>{
           {Qt::Key_U, "underline"}, {Qt::Key_H, "smallcaps"}, {Qt::Key_K, "allcaps"}}) {
    scene.press(key, kCtrlShift);
    findings.expect(scene.runs().front().kept == token, std::string("no ") + token + " but " + scene.runs().front().kept);
    scene.press(key, kCtrlShift);
    findings.expect(scene.runs().front().kept == "-", std::string(token) + " stays on");
  }
  // A held key goes on with the steps and leaves a setting alone.
  const auto repeat = [&](int key, Qt::KeyboardModifiers modifiers) {
    QKeyEvent event(QEvent::KeyPress, key, modifiers, QString(), true);
    QApplication::sendEvent(editor, &event);
    scene.settle();
    findings.expect(event.isAccepted(), "a repeated key goes past the editor");
  };
  repeat(Qt::Key_U, kCtrlShift);
  findings.expect(scene.runs().front().kept == "-", "a held Ctrl+Shift+U flips the underline");
  repeat(Qt::Key_Greater, kCtrlShift);
  repeat(Qt::Key_Greater, kCtrlShift);
  findings.expect(std::abs(scene.runs().front().size - 44.0) < 0.01, "a held Ctrl+Shift+> does not go on");
  send_key(*editor, Qt::Key_Escape);

  // In a box, and with the last line where the paragraph was aligned.
  CHECK(run_script(scene.window,
                   QStringLiteral("app.activeDocument.addTextLayer('A paragraph that is long enough to wrap in its box.',"
                                  " {font: 'Carlito', size: 40, x: 60, y: 60, box: {width: 300, height: 300}}).name ="
                                  " 'Box';")));
  const auto* box = layer_named(std::as_const(scene.document()), "Box");
  CHECK(box != nullptr);
  MainWindowTestAccess::edit_text_layer(scene.window, box->id());
  scene.settle();
  CHECK(scene.editor() != nullptr);
  const auto alignment = [&scene] {
    return patchy::ui::paragraph_alignment_name(scene.editor()->document()->firstBlock().blockFormat()).toStdString();
  };
  for (const auto& [side, justified] : std::initializer_list<std::pair<int, const char*>>{
           {Qt::Key_L, "justify"}, {Qt::Key_C, "justifyCenter"}, {Qt::Key_R, "justifyRight"}}) {
    scene.press(side, kCtrlShift);
    scene.press(Qt::Key_J, kCtrlShift);
    findings.expect(alignment() == justified, std::string("Ctrl+Shift+J gives ") + alignment() + ", not " + justified);
    scene.press(Qt::Key_J, kCtrlShift);
    findings.expect(alignment() == justified, std::string("Ctrl+Shift+J again gives ") + alignment());
  }
  scene.press(Qt::Key_F, kCtrlShift);
  findings.expect(alignment() == "justifyAll", "Ctrl+Shift+F gives " + alignment());
  send_key(*scene.editor(), Qt::Key_Escape);
  findings.finish();
}

// A caret between two letters: its number, its undo, what a typed letter takes, and the places
// where there is no gap to kern.
void ui_text_kerning_keys_move_the_letters_at_the_caret() {
  Findings findings;
  Scene scene(QStringLiteral("HHAV\nHH"), {{7, 100.0}});  // six letters and a break
  auto* editor = scene.open();
  const auto caret = [&scene](int position) { scene.select(position, position); };
  const auto kept = [&scene] {
    std::string out;
    for (const auto& run : scene.runs()) {
      out += (out.empty() ? "" : " ") + std::to_string(run.length) + ":" + run.kept;
    }
    return out;
  };
  const auto expect = [&](const std::string& wanted, const std::string& what) {
    findings.expect(kept() == wanted, what + " gives \"" + kept() + "\", not \"" + wanted + "\"");
  };
  expect("6:-", "the plain text");

  caret(1);
  const auto steps = editor->document()->availableUndoSteps();
  scene.press(Qt::Key_Right, kSpacing);
  expect("1:kern:20 5:-", "one press");
  findings.expect(scene.message() == QStringLiteral("Kerning: 20"), "the status bar says " + scene.message().toStdString());
  findings.expect(editor->textCursor().position() == 1 && !editor->textCursor().hasSelection(), "the caret moved");
  findings.expect(editor->document()->availableUndoSteps() == steps + 1, "a press is not one undo step");
  scene.press(Qt::Key_Right, kSpacing);
  scene.press(Qt::Key_Left, kSpacing);
  scene.press(Qt::Key_Left, kSpacing);
  scene.press(Qt::Key_Left, kSpacing);
  expect("1:kern:-20 5:-", "two up and three down");
  scene.undo();
  scene.settle();
  expect("1:kern:0 5:-", "an undo");
  while (editor->document()->availableUndoSteps() > steps) {
    scene.undo();
  }
  scene.settle();
  expect("6:-", "every undo");

  // The font kerns A and V, so the first press goes on from there: the letters always move the
  // way the arrow points.
  caret(3);
  scene.press(Qt::Key_Left, kSpacing);
  const auto pair = scene.runs();
  CHECK(pair.size() == 3U);
  const auto number = QString::fromStdString(pair[1].kept).section(QLatin1Char(':'), 1).toDouble();
  findings.expect(pair[1].length == 1 && number < -20.0, "A before V starts from 0: " + kept());
  // What is typed there is kerned by the font, and the number stays with its gap.
  scene.press(Qt::Key_H);
  findings.expect(editor->toPlainText() == QStringLiteral("HHAhV\nHH") || editor->toPlainText().size() == 8,
                  "typing gives " + editor->toPlainText().toStdString());
  const auto typed = scene.runs();
  findings.expect(typed.size() == 3U && typed[1].length == 1 && typed[2].kept == "-", "a typed letter takes it: " + kept());
  scene.undo();
  scene.undo();
  scene.settle();

  // No gap at either end of a paragraph, and nothing else happens there.
  const auto plain = kept();
  for (const int position : {0, 4, 5, 7}) {
    caret(position);
    const auto undo_steps = editor->document()->availableUndoSteps();
    scene.press(Qt::Key_Left, kSpacing);
    scene.press(Qt::Key_Right, kSpacing);
    findings.expect(kept() == plain && editor->document()->availableUndoSteps() == undo_steps,
                    "position " + std::to_string(position) + " changes " + kept());
    findings.expect(scene.message() == QStringLiteral("Kerning: put the caret between two letters"),
                    "position " + std::to_string(position) + " says " + scene.message().toStdString());
    findings.expect(editor->textCursor().position() == position && QApplication::activePopupWidget() == nullptr,
                    "position " + std::to_string(position) + " moves the caret or opens a menu");
  }
  editor->selectAll();
  editor->textCursor().removeSelectedText();
  scene.settle();
  scene.press(Qt::Key_Left, kSpacing);
  findings.expect(editor->toPlainText().isEmpty(), "an empty layer gets text");
  send_key(*editor, Qt::Key_Escape);

  // Photoshop draws no font kerning in the gap before a kerned letter, so the applied text states
  // that gap's number: A and V stay as they were, in every program.
  Scene pairs(QStringLiteral("HAVH"), {{4, 100.0}});
  pairs.open();
  pairs.select(2, 2);
  pairs.press(Qt::Key_Right, kSpacing);
  const auto from_font = pairs.runs().at(1).kept;  // one step above the font's own number
  const auto font_number = QString::fromStdString(from_font).section(QLatin1Char(':'), 1).toInt() - 20;
  pairs.undo();
  pairs.select(3, 3);
  pairs.press(Qt::Key_Right, kSpacing);
  const std::vector<Run> shown{{2, 100.0}, {1, 100.0, 0.0, 0.0, "kern:20"}, {1, 100.0}};
  findings.expect(pairs.runs() == shown, "a number after V gives " + text_of(pairs.runs()));
  pairs.commit();
  pairs.open();
  const std::vector<Run> applied{{1, 100.0},
                                 {1, 100.0, 0.0, 0.0, "kern:" + std::to_string(font_number)},
                                 {1, 100.0, 0.0, 0.0, "kern:20"},
                                 {1, 100.0}};
  findings.expect(font_number < 0 && pairs.runs() == applied, "the applied text says " + text_of(pairs.runs()));
  send_key(*pairs.editor(), Qt::Key_Escape);

  // A script's new text is typed text too.
  Scene scripted(QStringLiteral("HH"), {{1, 40.0, 0.0, 0.0, "kern:300"}, {1}});
  CHECK(run_script(scripted.window, QStringLiteral("app.activeDocument.activeLayer.text = 'HHHH';")));
  scripted.open();
  findings.expect(text_of(scripted.runs()) == text_of({{4}}), "a script's text gets " + text_of(scripted.runs()));
  send_key(*scripted.editor(), Qt::Key_Escape);

  // In a column the keys are Up and Down.
  Scene column(QStringLiteral("HHHH"), {{4, 60.0}}, true);
  column.open();
  column.select(2, 2);
  const bool mac = patchy::ui::current_text_key_platform() == TextKeyPlatform::MacOS;
  column.press(Qt::Key_Down, mac ? kSpacing : Qt::KeyboardModifiers(Qt::AltModifier));
  const auto turned = column.runs();
  findings.expect(turned.size() == 3U && turned[1].length == 1 && turned[1].kept == "kern:20",
                  "a column gives " + text_of(turned));
  send_key(*column.editor(), Qt::Key_Escape);
  findings.finish();
}

// The dashed frame holds the letters as they are drawn: kerning and capitals are not in the
// editor's own document, and a frame sized from that one ended inside the last letter.
void ui_text_edit_frame_holds_kerned_and_capital_letters() {
  Findings findings;
  for (const bool centered : {false, true}) {
    const auto where = std::string(centered ? "centered" : "left");
    Scene scene(QStringLiteral("hhhh"), {{1, 100.0, 0.0, 0.0, "kern:1480"}, {3, 100.0}});
    auto* editor = scene.open();
    if (centered) {
      scene.press(Qt::Key_C, kCtrlShift);
    }
    scene.select(1, 1);
    scene.press(Qt::Key_Right, kSpacing);
    findings.expect(scene.message() == QStringLiteral("Kerning: 1500"), "the status bar says " + scene.message().toStdString());
    // The editor's own document has the letters without the 150 px. A left-aligned frame keeps room.
    const auto slack = editor->width() - editor->document()->idealWidth() - 150.0;
    findings.expect(slack >= 0.0 && (!centered || slack <= 10.0),
                    where + " frame is " + std::to_string(slack) + " px wider than the kerned letters");
    editor->selectAll();
    scene.press(Qt::Key_K, kCtrlShift);
    findings.expect(!scene.message().startsWith(QStringLiteral("Kerning")), "the kerning stays in the status bar");
    const auto capitals = editor->width();
    send_key(*editor, Qt::Key_Escape);

    Scene typed(QStringLiteral("HHHH"), {{1, 100.0, 0.0, 0.0, "kern:1500"}, {3, 100.0}});
    editor = typed.open();
    if (centered) {
      typed.press(Qt::Key_C, kCtrlShift);
    }
    const auto typed_width = static_cast<int>(std::ceil(editor->document()->idealWidth() + 150.0)) + 6;
    findings.expect(centered ? std::abs(capitals - typed_width) <= 2 : capitals >= typed_width,
                    where + " frame around All Caps is " + std::to_string(capitals) + " wide, around capitals " +
                        std::to_string(typed_width));
    send_key(*editor, Qt::Key_Escape);
  }
  findings.finish();
}

// The same keys run their application commands outside an edit and never inside one.
void ui_text_edit_keys_leave_application_commands_alone() {
  Findings findings;
  Scene scene(QStringLiteral("Title"), {{5}});
  int fired = 0;
  const std::vector<std::pair<int, Qt::KeyboardModifiers>> keys = {
      {Qt::Key_L, kCtrlShift}, {Qt::Key_C, kCtrlShift}, {Qt::Key_R, kCtrlShift}, {Qt::Key_J, kCtrlShift},
      {Qt::Key_F, kCtrlShift}, {Qt::Key_B, kCtrlShift}, {Qt::Key_I, kCtrlShift}, {Qt::Key_U, kCtrlShift},
      {Qt::Key_H, kCtrlShift}, {Qt::Key_K, kCtrlShift}, {Qt::Key_Q, kTrackingZero}, {Qt::Key_Greater, kCtrlShift},
      {Qt::Key_Less, kCtrlShift}, {Qt::Key_A, kCtrlShift | Qt::AltModifier}, {Qt::Key_Left, kSpacing},
      {Qt::Key_Right, kSpacing}, {Qt::Key_Up, kLeading}, {Qt::Key_Down, kLeading}};
  const auto overridden = [](QWidget& widget, int key, Qt::KeyboardModifiers modifiers) {
    QKeyEvent event(QEvent::ShortcutOverride, key, modifiers);
    event.ignore();
    QApplication::sendEvent(&widget, &event);
    return event.isAccepted();
  };
  for (const auto& [key, modifiers] : keys) {
    findings.expect(!overridden(*scene.canvas, key, modifiers),
                    "the canvas keeps key " + std::to_string(key) + " from its command");
  }
  auto* desaturate = require_action(scene.window, "imageAdjustDesaturateAction");
  CHECK(desaturate != nullptr);
  auto* editor = scene.open();
  scene.select(0, 5);
  for (const auto& [key, modifiers] : keys) {
    findings.expect(overridden(*editor, key, modifiers), "the editor lets key " + std::to_string(key) + " go");
  }
  QObject::connect(desaturate, &QAction::triggered, desaturate, [&fired] { ++fired; });
  scene.press(Qt::Key_U, kCtrlShift);
  findings.expect(fired == 0 && scene.editor() != nullptr, "Ctrl+Shift+U desaturates during an edit");
  // AltGr+Shift+A types a letter on a Polish keyboard.
  QKeyEvent polish(QEvent::KeyPress, Qt::Key_A, kCtrlShift | Qt::AltModifier, QString(QChar(0x0104)));
  QApplication::sendEvent(editor, &polish);
  scene.settle();
#ifndef Q_OS_MACOS
  findings.expect(editor->toPlainText() == QString(QChar(0x0104)),
                  "AltGr+Shift+A gives " + editor->toPlainText().toStdString());
#endif
  send_key(*editor, Qt::Key_Escape);
  findings.finish();
}

// Ctrl+Enter opens the active text layer with its text selected and, in an edit, applies it: one
// press never does both. A path chosen in the Paths panel comes first; other layers ignore it.
void ui_ctrl_enter_edits_the_active_text_layer() {
  Findings findings;
  Scene scene(QStringLiteral("Title"), {{5}});
  const auto id = scene.layer().id();
  for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
    scene.press(*scene.canvas, key, kCtrl);
    CHECK(scene.editor() != nullptr);
    findings.expect(scene.editor()->textCursor().selectedText() == QStringLiteral("Title"), "the text is not selected");
    scene.press(*scene.editor(), key, kCtrl);
    (void)wait_for_text_editor_closed(*scene.canvas, 3000);
    scene.settle();
    findings.expect(scene.editor() == nullptr, "the Ctrl+Enter that applies opens the text again");
  }
  // Held down, the key that applied an edit reaches the canvas as a repeat.
  QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Return, kCtrl, QString(), true);
  QApplication::sendEvent(scene.canvas, &repeat);
  scene.settle();
  findings.expect(scene.editor() == nullptr, "a repeat opens the text");

  // From the Layers panel too.
  auto* list = scene.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(list != nullptr);
  scene.press(*list, Qt::Key_Return, kCtrl);
  findings.expect(scene.editor() != nullptr, "the Layers panel does not open it");
  if (scene.editor() != nullptr) {
    scene.commit();
  }

  // Locked: a message, no edit and the same tool. Hidden: as a double-click on the layer.
  const auto tool = scene.canvas->tool();
  scene.document().find_layer(id)->set_lock_flags(patchy::kLayerLockImagePixels);
  scene.press(*scene.canvas, Qt::Key_Return, kCtrl);
  findings.expect(scene.editor() == nullptr && scene.message() == QStringLiteral("Layer pixels are locked."),
                  "a locked layer: " + scene.message().toStdString());
  findings.expect(scene.canvas->tool() == tool, "a locked layer changes the tool");
  scene.document().find_layer(id)->set_lock_flags(patchy::kLayerLockNone);

  // A layer without text leaves the key alone.
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.addLayer('Paint');")));
  scene.settle();
  scene.press(*scene.canvas, Qt::Key_Return, kCtrl);
  findings.expect(scene.editor() == nullptr, "a pixel layer opens an edit");

  // A path chosen in the Paths panel loads as a selection instead.
  CHECK(run_script(scene.window,
                   QStringLiteral("const d = app.activeDocument; d.addPath('Box', {subpaths: [{closed: true, anchors: ["
                                  "{x: 10, y: 10}, {x: 90, y: 10}, {x: 90, y: 60}, {x: 10, y: 60}]}]});")));
  scene.document().set_active_layer(id);
  MainWindowTestAccess::refresh_layer_ui(scene.window);
  MainWindowTestAccess::refresh_paths_panel(scene.window);
  auto* paths = scene.window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths != nullptr && paths->count() >= 1);
  paths->setCurrentRow(0);
  scene.settle();
  scene.press(*scene.canvas, Qt::Key_Return, kCtrl);
  findings.expect(scene.editor() == nullptr && scene.canvas->has_selection(), "the chosen path does not come first");
  findings.finish();
}

// Where ink starts and ends along the text, letter by letter (letters that touch are one piece).
std::vector<std::pair<int, int>> ink_pieces(const QImage& image, bool down) {
  std::vector<std::pair<int, int>> pieces;
  bool inside = false;
  for (int along = 0; along < (down ? image.height() : image.width()); ++along) {
    bool ink = false;
    for (int across = 0; !ink && across < (down ? image.width() : image.height()); ++across) {
      const auto pixel = down ? image.pixel(across, along) : image.pixel(along, across);
      ink = qAlpha(pixel) > 127;
    }
    if (ink && inside) {
      pieces.back().second = along + 1;
    } else if (ink) {
      pieces.emplace_back(along, along + 1);
    }
    inside = ink;
  }
  return pieces;
}

// Photoshop 2027's own file (scripts/dev/text-tracking/capture-kerning.jsx with FIXTURE): each
// layer's pixels are Photoshop's until Patchy lays the text out again, and then every letter must
// stand where Photoshop had it.
void ui_text_kerning_matches_photoshop() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  if (!QFontDatabase::hasFamily(QStringLiteral("Arial"))) {
    patchy::test::skip("Arial is not installed");
    return;
  }
  Findings findings;
  MainWindow window;
  show_window(window);
  window.add_document_session(patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path(
                                  "photoshop-text-kerning.psd")),
                              QStringLiteral("Photoshop Kerning"));
  QApplication::processEvents();
  const auto letters_of = [&window] {
    std::vector<std::pair<std::string, std::vector<std::pair<int, int>>>> out;
    for (const auto& layer : std::as_const(MainWindowTestAccess::document(window)).layers()) {
      const bool down = layer.name().starts_with("vertical");
      auto pieces = ink_pieces(
          patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32), down);
      const auto origin = down ? layer.bounds().y : layer.bounds().x;
      for (auto& [from, to] : pieces) {
        from += origin;
        to += origin;
      }
      out.emplace_back(layer.name(), std::move(pieces));
    }
    return out;
  };
  const auto theirs = letters_of();
  require_action(window, "typeUpdateAllTextLayersAction")->trigger();
  CHECK(process_events_until([&window] { return require_canvas(window)->render_settled(); }, 20000));
  const auto ours = letters_of();
  CHECK(ours.size() == theirs.size());
  // Kept for the Photoshop readback (docs/photoshop-com.md).
  ensure_artifact_dir();
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  if (QFile out(QStringLiteral("test-artifacts/text-kerning-update-all.psd")); out.open(QIODevice::WriteOnly)) {
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  }
  int checked = 0;
  for (std::size_t layer = 0; layer < ours.size(); ++layer) {
    const auto& [name, mine] = ours[layer];
    const auto& original = theirs[layer].second;
    if (original.empty()) {
      continue;  // the empty first layer
    }
    bool same = mine.size() == original.size();
    std::string where;
    for (std::size_t index = 0; index < std::max(mine.size(), original.size()); ++index) {
      if (index < mine.size() && index < original.size()) {
        same = same && std::abs(mine[index].first - original[index].first) <= 2 &&
               std::abs(mine[index].second - original[index].second) <= 2;
      }
      const auto piece = [index](const auto& pieces) {
        return index < pieces.size() ? std::to_string(pieces[index].first) + "-" + std::to_string(pieces[index].second)
                                     : std::string("none");
      };
      where += " " + piece(mine) + " (" + piece(original) + ")";
    }
    std::printf("  %s: Patchy (Photoshop)%s\n", name.c_str(), where.c_str());
    findings.expect(same, name + " is laid out otherwise");
    ++checked;
  }
  CHECK(checked == 13);
  findings.finish();
}

// Two letters in every kind of text: a number moves the second one by that much of the size, and 0
// takes the font's own kerning away.
void ui_text_kerning_is_the_same_in_every_kind_of_text() {
  register_carlito();
  Findings findings;
  struct Kind {
    const char* name;
    bool boxed{false};
    bool photoshop{false};
    bool vertical{false};
    QTransform transform{};
    bool path{false};
  };
  const std::vector<Kind> kinds = {{"point"},
                                   {"box", true},
                                   {"Photoshop point", false, true},
                                   {"Photoshop box", true, true},
                                   {"turned point", false, false, false, QTransform().rotate(90.0)},
                                   {"turned Photoshop point", false, true, false, QTransform().rotate(90.0)},
                                   {"doubled Photoshop point", false, true, false, QTransform().scale(2.0, 2.0)},
                                   {"vertical point", false, false, true},
                                   {"vertical box", true, false, true},
                                   {"on a path", true, true, false, QTransform(), true}};
  const auto settings_of = [](const Kind& kind, const QString& text) {
    patchy::ui::TextToolSettings settings;
    settings.text = text;
    settings.family = QStringLiteral("Carlito");
    settings.size = 100;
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
  };
  const auto runs_of = [](const char* kept) {
    return QStringLiteral("v9\n0\t1\t100\t0\t0\t#000000\tCarlito\tauto\t0\t1\t1\t0\t\t0\t0\t0\t%1"
                          "\n1\t1\t100\t0\t0\t#000000\tCarlito\tauto\t0\t1\t1\t0\t\t0\t0\t0\t-")
        .arg(QLatin1String(kept));
  };
  // From the start of the first letter's ink to the start of the second's.
  const auto drawn_step = [&](const Kind& kind, const QString& text, const char* kept) {
    const auto rendered = patchy::ui::render_text_pixels_with_local_rect(
        settings_of(kind, text), Qt::black, 900, QString(), runs_of(kept), std::nullopt, 1.0, kind.transform);
    auto image = patchy::ui::qimage_from_pixel_buffer(rendered.pixels).convertToFormat(QImage::Format_ARGB32);
    const bool turned = std::abs(kind.transform.m12()) > 0.5;
    const auto pieces = ink_pieces(image, kind.vertical || turned);
    return pieces.size() == 2U ? static_cast<double>(pieces[1].first - pieces[0].first) /
                                     std::hypot(kind.transform.m11(), kind.transform.m12())
                               : -1000.0;
  };
  const auto caret_step = [&](const Kind& kind, const QString& text, const char* kept) {
    const auto plan = patchy::ui::build_text_render_plan(settings_of(kind, text), Qt::black, 900, QString(),
                                                         runs_of(kept), std::nullopt, 1.0, kind.transform, 1.0);
    const auto line = plan.built.document->begin().layout()->lineAt(0);
    const auto scale = std::hypot(plan.document_transform.m11(), plan.document_transform.m12());
    return (line.cursorToX(1) - line.cursorToX(0)) * scale /
           std::hypot(kind.transform.m11(), kind.transform.m12());
  };
  for (const auto& kind : kinds) {
    const auto plain = drawn_step(kind, QStringLiteral("HH"), "kern:0");
    findings.expect(plain > 0.0, std::string(kind.name) + ": two letters are not two pieces");
    for (const auto& [kept, wanted] : std::initializer_list<std::pair<const char*, double>>{
             {"-", 0.0}, {"kern:optical", 0.0}, {"kern:300", 30.0}, {"kern:-50", -5.0}}) {
      const auto moved = drawn_step(kind, QStringLiteral("HH"), kept) - plain;
      findings.expect(std::abs(moved - wanted) <= 1.5, std::string(kind.name) + ", " + kept + ": the letter moves " +
                                                           std::to_string(moved) + " px, not " + std::to_string(wanted));
      if (!kind.vertical) {
        const auto caret = caret_step(kind, QStringLiteral("HH"), kept) - caret_step(kind, QStringLiteral("HH"), "kern:0");
        findings.expect(std::abs(caret - wanted) <= 0.6, std::string(kind.name) + ", " + kept + ": the caret moves " +
                                                             std::to_string(caret) + " px, not " + std::to_string(wanted));
      }
    }
    if (!kind.vertical) {
      // The font kerns A and V closer together; number 0 does not.
      const auto caret = caret_step(kind, QStringLiteral("AV"), "-") - caret_step(kind, QStringLiteral("AV"), "kern:0");
      findings.expect(caret < -1.0, std::string(kind.name) + ": \"no kerning\" moves A and V by " + std::to_string(-caret));
    }
  }

  // Convert to Shape draws from the same plan.
  const auto shape_width = [&](const char* kept) {
    Scene scene(QStringLiteral("HH"), {{1, 100.0, 0.0, 0.0, kept}, {1, 100.0}});
    CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.activeLayer.convertToShape();")));
    scene.settle();
    const auto* found = layer_named(std::as_const(scene.document()), "Title");
    CHECK(found != nullptr && !patchy::layer_is_text(*found));
    return found->bounds().width;
  };
  const auto widened = shape_width("kern:300") - shape_width("kern:0");
  findings.expect(std::abs(widened - 30) <= 1, "the shape is " + std::to_string(widened) + " px wider, not 30");
  findings.finish();
}

}  // namespace

std::vector<patchy::test::TestCase> text_edit_shortcut_tests() {
  return {
      {"ui_text_edit_keys_by_platform", ui_text_edit_keys_by_platform},
      {"ui_text_edit_keys_step_each_selected_run_from_its_own_value",
       ui_text_edit_keys_step_each_selected_run_from_its_own_value},
      {"ui_text_edit_keys_align_and_style", ui_text_edit_keys_align_and_style},
      {"ui_text_kerning_keys_move_the_letters_at_the_caret", ui_text_kerning_keys_move_the_letters_at_the_caret},
      {"ui_text_edit_frame_holds_kerned_and_capital_letters", ui_text_edit_frame_holds_kerned_and_capital_letters},
      {"ui_text_edit_keys_leave_application_commands_alone", ui_text_edit_keys_leave_application_commands_alone},
      {"ui_ctrl_enter_edits_the_active_text_layer", ui_ctrl_enter_edits_the_active_text_layer},
      {"ui_text_kerning_matches_photoshop", ui_text_kerning_matches_photoshop},
      {"ui_text_kerning_is_the_same_in_every_kind_of_text", ui_text_kerning_is_the_same_in_every_kind_of_text},
  };
}
