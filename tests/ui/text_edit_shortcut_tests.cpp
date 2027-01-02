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
#include "ui/dialog_utils.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/text_document.hpp"
#include "ui/text_edit_keys.hpp"
#include "ui/text_kerning_spin_box.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_path_layout.hpp"
#include "ui/text_render.hpp"
#include "ui/theme_manager.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QStatusBar>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextLayout>
#include <QTimer>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <tuple>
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
constexpr auto kCtrlAlt = Qt::ControlModifier | Qt::AltModifier;
constexpr auto kCtrlAltShift = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
#ifdef Q_OS_MACOS
constexpr auto kSpacing = kCtrlAlt;
constexpr auto kSpacingLarge = kCtrlAltShift;
constexpr auto kLeading = kCtrlAlt;
constexpr double kLeadingStep = 5.0;
constexpr auto kBaseline = kCtrlAltShift;
constexpr auto kTrackingZero = Qt::MetaModifier | Qt::ShiftModifier;
#else
constexpr Qt::KeyboardModifiers kSpacing = Qt::AltModifier;
constexpr auto kSpacingLarge = kCtrlAlt;
constexpr Qt::KeyboardModifiers kLeading = Qt::ControlModifier;
constexpr double kLeadingStep = 2.0;
constexpr auto kBaseline = Qt::AltModifier | Qt::ShiftModifier;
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
  double shift{0.0};

  [[nodiscard]] std::string text() const {
    const auto number = [](double value) { return QString::number(value, 'f', 2).toStdString(); };
    return std::to_string(length) + " letters, " + number(size) + " px, tracking " + number(tracking) + ", leading " +
           (leading > 0.0 ? number(leading) : std::string("auto")) + ", " + kept + ", shift " + number(shift);
  }
  bool operator==(const Run& other) const {
    return length == other.length && std::abs(size - other.size) < 0.01 && std::abs(tracking - other.tracking) < 0.01 &&
           std::abs(leading - other.leading) < 0.01 && kept == other.kept && std::abs(shift - other.shift) < 0.01;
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
    text += QStringLiteral("\n%1\t%2\t%3\t0\t0\t#1040c0\tCarlito\t%4\t%5\t1\t1\t0\t\t0\t0\t%6\t%7")
                .arg(start)
                .arg(run.length)
                .arg(run.size)
                .arg(run.leading > 0.0 ? QString::number(run.leading) : QStringLiteral("auto"))
                .arg(run.tracking)
                .arg(run.shift)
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
        run.shift = format.property(patchy::ui::kTextBaselineShiftFormatProperty).toDouble() / zoom;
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
  const auto kMetaShift = Qt::MetaModifier | Qt::ShiftModifier;
  // The arrows with every mix of modifiers: along the text (Left and Right), then across it (Up and
  // Down). What is not listed stays the system's, such as Option+Shift+arrow, which selects on a Mac.
  using Pair = std::optional<std::pair<TextEditKey, TextEditKey>>;
  const Pair kSpacingKeys{{TextEditKey::SpacingDown, TextEditKey::SpacingUp}};
  const Pair kSpacingLargeKeys{{TextEditKey::SpacingDownLarge, TextEditKey::SpacingUpLarge}};
  const Pair kLeadingKeys{{TextEditKey::LeadingDown, TextEditKey::LeadingUp}};
  const Pair kLeadingFineKeys{{TextEditKey::LeadingDownFine, TextEditKey::LeadingUpFine}};
  const Pair kLeadingLargeKeys{{TextEditKey::LeadingDownLarge, TextEditKey::LeadingUpLarge}};
  const Pair kBaselineKeys{{TextEditKey::BaselineUp, TextEditKey::BaselineDown}};
  const Pair kBaselineLargeKeys{{TextEditKey::BaselineUpLarge, TextEditKey::BaselineDownLarge}};
  const auto arrows = [&](Qt::KeyboardModifiers held, bool mac, bool selection) -> std::pair<Pair, Pair> {
    if (held == Qt::AltModifier) {
      return !mac || selection ? std::pair{kSpacingKeys, kLeadingFineKeys} : std::pair<Pair, Pair>{};
    }
    if (held == kCtrlAlt) {
      return {mac ? kSpacingKeys : kSpacingLargeKeys, kLeadingLargeKeys};
    }
    if (held == kCtrlAltShift) {
      return mac ? std::pair{kSpacingLargeKeys, kBaselineKeys} : std::pair{Pair{}, kBaselineLargeKeys};
    }
    if (!mac && held == (Qt::AltModifier | Qt::ShiftModifier)) {
      return {kSpacingKeys, kBaselineKeys};
    }
    return {Pair{}, !mac && held == kCtrl ? kLeadingKeys : Pair{}};
  };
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
      expect("Ctrl+Meta+Shift+Q" + on, key_event(Qt::Key_Q, kMetaShift | kCtrl), selection, false, platform,
             mac ? std::optional(TextEditKey::TrackingZero) : std::nullopt);

      for (int mix = 0; mix < 16; ++mix) {
        Qt::KeyboardModifiers held;
        held.setFlag(Qt::ControlModifier, (mix & 1) != 0);
        held.setFlag(Qt::AltModifier, (mix & 2) != 0);
        held.setFlag(Qt::ShiftModifier, (mix & 4) != 0);
        held.setFlag(Qt::MetaModifier, (mix & 8) != 0);
        const auto [along, across] = arrows(held, mac, selection);
        // In columns the same keys are turned with the text: the next column is on the left, and
        // raised letters go to the right.
        for (const auto& [key, pair, second, turned] : std::initializer_list<std::tuple<int, Pair, bool, int>>{
                 {Qt::Key_Left, along, false, Qt::Key_Up},
                 {Qt::Key_Right, along, true, Qt::Key_Down},
                 {Qt::Key_Up, across, false, Qt::Key_Right},
                 {Qt::Key_Down, across, true, Qt::Key_Left}}) {
          const auto wanted = pair.has_value() ? std::optional(second ? pair->second : pair->first) : std::nullopt;
          const auto what = "arrow " + std::to_string(key - Qt::Key_Left) + ", modifiers " + std::to_string(mix) +
                            (selection ? ", a selection" : ", a caret") + on;
          expect(what, key_event(key, held), selection, false, platform, wanted);
          expect("keypad " + what, key_event(key, held | Qt::KeypadModifier), selection, false, platform, wanted);
          expect("vertical " + what, key_event(turned, held), selection, true, platform, wanted);
        }
      }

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
  const std::vector<Run> before = {{2, 40.0, 0.0, 50.0}, {4, 40.0, 10.0, 50.0}, {6, 60.0, 50.0, 70.0, "-", 4.0}};
  struct Case {
    const char* name;
    int key;
    Qt::KeyboardModifiers modifiers;
    std::function<void(Run&)> change;
    bool selection_only{false};  // a Mac's Option+arrow, which moves a caret
  };
  const std::vector<Case> cases = {
      {"tracking down", Qt::Key_Left, kSpacing, [](Run& run) { run.tracking -= 20.0; }},
      {"tracking up", Qt::Key_Right, kSpacing, [](Run& run) { run.tracking += 20.0; }},
      {"tracking 0", Qt::Key_Q, kTrackingZero, [](Run& run) { run.tracking = 0.0; }},
      {"size up", Qt::Key_Greater, kCtrlShift, [](Run& run) { run.size += 2.0; }},
      {"size down", Qt::Key_Less, kCtrlShift, [](Run& run) { run.size -= 2.0; }},
      {"tracking down by 100", Qt::Key_Left, kSpacingLarge, [](Run& run) { run.tracking -= 100.0; }},
      {"tracking up by 100", Qt::Key_Right, kSpacingLarge, [](Run& run) { run.tracking += 100.0; }},
      {"leading up", Qt::Key_Down, kLeading, [](Run& run) { run.leading += kLeadingStep; }},
      {"leading down", Qt::Key_Up, kLeading, [](Run& run) { run.leading -= kLeadingStep; }},
      {"baseline up", Qt::Key_Up, kBaseline, [](Run& run) { run.shift += 1.0; }},
      {"baseline down", Qt::Key_Down, kBaseline, [](Run& run) { run.shift -= 1.0; }},
#ifdef Q_OS_MACOS
      {"leading up by 1", Qt::Key_Down, Qt::AltModifier, [](Run& run) { run.leading += 1.0; }, true},
      {"leading down by 1", Qt::Key_Up, Qt::AltModifier, [](Run& run) { run.leading -= 1.0; }, true},
#else
      {"tracking up with Shift", Qt::Key_Right, Qt::AltModifier | Qt::ShiftModifier,
       [](Run& run) { run.tracking += 20.0; }},
      {"leading up by 1", Qt::Key_Down, Qt::AltModifier, [](Run& run) { run.leading += 1.0; }},
      {"leading down by 1", Qt::Key_Up, Qt::AltModifier, [](Run& run) { run.leading -= 1.0; }},
      {"leading up by 5", Qt::Key_Down, kCtrlAlt, [](Run& run) { run.leading += 5.0; }},
      {"leading down by 5", Qt::Key_Up, kCtrlAlt, [](Run& run) { run.leading -= 5.0; }},
      {"baseline up by 5", Qt::Key_Up, kCtrlAltShift, [](Run& run) { run.shift += 5.0; }},
      {"baseline down by 5", Qt::Key_Down, kCtrlAltShift, [](Run& run) { run.shift -= 5.0; }},
#endif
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
      if (all && (item.key == Qt::Key_Left || item.key == Qt::Key_Right)) {
        continue;  // the caret's kerning: ui_text_kerning_keys_move_the_letters_at_the_caret
      }
      scene.press(item.key, item.modifiers);
      if (all && item.selection_only) {
        findings.expect(scene.runs() == before, what + " gives " + text_of(scene.runs()));
        continue;
      }
      auto wanted = before;
      for (std::size_t index = all ? 0U : 1U; index < wanted.size(); ++index) {
        item.change(wanted[index]);
      }
      if (wanted[0] == wanted[1] || (wanted[1].size == wanted[0].size && wanted[1].tracking == wanted[0].tracking &&
                                     wanted[1].leading == wanted[0].leading && wanted[1].kept == wanted[0].kept &&
                                     wanted[1].shift == wanted[0].shift)) {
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
  scene.press(Qt::Key_Right, kSpacingLarge);
  expect("1:kern:100 5:-", "a large step");
  findings.expect(scene.message() == QStringLiteral("Kerning: 100"),
                  "after a large step the status bar says " + scene.message().toStdString());
  scene.press(Qt::Key_Left, kSpacingLarge);
  scene.press(Qt::Key_Left, kSpacingLarge);
  expect("1:kern:-100 5:-", "two large steps down");
#ifndef Q_OS_MACOS
  scene.press(Qt::Key_Right, Qt::AltModifier | Qt::ShiftModifier);
  expect("1:kern:-80 5:-", "Alt+Shift+Right");
#endif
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

// The Character panel's Kerning field, used in its own event loop.
struct KerningField {
  Scene& scene;
  patchy::ui::TextKerningSpinBox& spin;
  QPushButton& metrics;

  // Runs `work` with the panel open.
  static void use(Scene& scene, const std::function<void(KerningField&)>& work) {
    auto* button = scene.window.findChild<QPushButton*>(QStringLiteral("textCharacterButton"));
    CHECK(button != nullptr);
    bool done = false;
    QTimer::singleShot(0, &scene.window, [&] {
      try {
        auto* dialog = find_top_level_dialog(QStringLiteral("textCharacterDialog"));
        CHECK(dialog != nullptr);
        auto* spin = dialog->findChild<patchy::ui::TextKerningSpinBox*>(QStringLiteral("textCharacterKerningSpin"));
        auto* metrics = dialog->findChild<QPushButton*>(QStringLiteral("textCharacterMetricsButton"));
        CHECK(spin != nullptr && metrics != nullptr);
        scene.settle();
        KerningField field{scene, *spin, *metrics};
        work(field);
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
  }

  [[nodiscard]] std::string shows() const {
    return spin.text().toStdString() + (spin.isEnabled() ? "" : " (off)") + (metrics.isEnabled() ? ", button" : "");
  }
  void enter(const char* number) {
    spin.setFocus();
    spin.selectAll();
    QTest::keyClicks(&spin, QLatin1String(number));
    QTest::keyClick(&spin, Qt::Key_Return);
    scene.settle();
  }
  void press_metrics() {
    metrics.click();
    scene.settle();
  }
};

std::string kerning_of(const Scene& scene) {
  std::string out;
  for (const auto& run : scene.runs()) {
    out += (out.empty() ? "" : " ") + std::to_string(run.length) + ":" + run.kept;
  }
  return out;
}

// With nothing selected the field is the gap at the caret: what it says there, live with the caret and
// with the keys, and what a number typed in it changes.
void ui_text_kerning_field_is_the_gap_at_the_caret() {
  Findings findings;
  Scene scene(QStringLiteral("HHAV\nHH"), {{7, 100.0}});
  auto* editor = scene.open();
  const auto caret = [&scene](int position) { scene.select(position, position); };
  KerningField::use(scene, [&](KerningField& field) {
    const auto expect = [&](const std::string& shown, const std::string& runs, const std::string& what) {
      findings.expect(field.shows() == shown, what + ": the field shows \"" + field.shows() + "\", not \"" + shown +
                                                  "\" with the caret at " +
                                                  std::to_string(editor->textCursor().position()));
      findings.expect(kerning_of(scene) == runs, what + " gives \"" + kerning_of(scene) + "\", not \"" + runs + "\"");
    };
    const std::string plain = "6:-";
    caret(1);
    expect("Metrics (0)", plain, "a pair the font leaves alone");
    caret(3);
    const auto by_font = field.spin.value();
    const auto font_word = "Metrics (" + std::to_string(by_font) + ")";
    findings.expect(by_font < -20, "A and V show " + std::to_string(by_font));
    expect(font_word, plain, "A and V");
    for (const double zoom : {0.25, 0.37, 2.0}) {
      scene.canvas->set_zoom(zoom);
      scene.settle();
      caret(3);
      expect(font_word, plain, "A and V at zoom " + std::to_string(zoom));
    }
    scene.canvas->set_zoom(1.0);
    scene.settle();
    for (const int position : {0, 4, 5, 7}) {
      caret(position);
      expect(" (off)", plain, "no gap at " + std::to_string(position));
    }
    scene.select(0, 4);
    expect("Metrics", plain, "a selection");

    // Looking at the field, leaving it, emptying it and putting its word back change nothing.
    caret(3);
    const auto revision = editor->document()->revision();
    auto* line = field.spin.findChild<QLineEdit*>();
    CHECK(line != nullptr);
    QTest::mouseClick(line, Qt::LeftButton, Qt::NoModifier, QPoint(4, line->height() / 2));
    findings.expect(line->selectedText() == line->text(), "a click selects \"" + line->selectedText().toStdString() + "\"");
    QTest::keyClick(&field.spin, Qt::Key_Return);
    field.spin.setFocus();
    field.metrics.setFocus();
    field.spin.setFocus();
    field.spin.selectAll();
    QTest::keyClick(&field.spin, Qt::Key_Backspace);
    findings.expect(field.spin.text().isEmpty(), "the word cannot be erased");
    field.metrics.setFocus();
    scene.settle();
    expect(font_word, plain, "an emptied field left");
    field.spin.setFocus();
    line->setCursorPosition(static_cast<int>(line->text().size()));
    QTest::keyClicks(&field.spin, "abc M-");
    findings.expect(field.spin.text().toStdString() == font_word, "the field takes letters: " + field.spin.text().toStdString());
    line->setCursorPosition(1);
    QTest::keyClick(&field.spin, Qt::Key_Backspace);
    QTest::keyClick(&field.spin, Qt::Key_Return);
    expect(font_word, plain, "a letter taken off the word");
    findings.expect(editor->document()->revision() == revision, "only looking wrote something");

    // A number, by typing, one Undo step each; 0 is not Metrics.
    field.enter("50");
    expect("50, button", "2:- 1:kern:50 3:-", "50 typed");
    const auto steps = editor->document()->availableUndoSteps();
    field.enter("50");
    findings.expect(editor->document()->availableUndoSteps() == steps, "the same number again is an Undo step");
    field.enter("0");
    expect("0, button", "2:- 1:kern:0 3:-", "0 typed");
    field.press_metrics();
    expect(font_word, plain, "the Metrics button");
    scene.undo();
    expect("0, button", "2:- 1:kern:0 3:-", "Undo");
    scene.undo();
    expect("50, button", "2:- 1:kern:50 3:-", "a second Undo");
    scene.undo();
    expect(font_word, plain, "a third Undo");
    // The number behind the word is a setting of its own once it is typed.
    field.enter(std::to_string(by_font).c_str());
    expect(std::to_string(by_font) + ", button", "2:- 1:kern:" + std::to_string(by_font) + " 3:-", "the font's number typed");
    field.press_metrics();
    field.spin.stepBy(1);
    scene.settle();
    expect(std::to_string(by_font + 10) + ", button", "2:- 1:kern:" + std::to_string(by_font + 10) + " 3:-", "the + button");
    field.press_metrics();

    // The keys and the field are one setting.
    scene.press(Qt::Key_Right, kSpacing);
    expect(std::to_string(by_font + 20) + ", button", "2:- 1:kern:" + std::to_string(by_font + 20) + " 3:-", "the key");
    findings.expect(scene.message() == QStringLiteral("Kerning: %1").arg(by_font + 20), "the key's message is gone");
    field.enter("-300");
    findings.expect(!scene.message().startsWith(QStringLiteral("Kerning")), "the status bar still has the key's number");
    scene.press(Qt::Key_Left, kSpacing);
    expect("-320, button", "2:- 1:kern:-320 3:-", "the key after the field");

    // What is typed in that gap does not take its number.
    editor->setFocus();
    scene.press(Qt::Key_H);
    findings.expect(kerning_of(scene) == "2:- 1:kern:-320 4:-", "a typed letter gives " + kerning_of(scene));
    editor->selectAll();
    editor->textCursor().removeSelectedText();
    scene.settle();
    findings.expect(field.shows() == " (off)", "an empty text shows " + field.shows());
  });
  send_key(*editor, Qt::Key_Escape);

  // Letters of several characters, and a column.
  Scene marked(QString::fromUtf8("He\xCC\x81V"), {{4, 100.0}});
  editor = marked.open();
  KerningField::use(marked, [&](KerningField& field) {
    marked.select(3, 3);
    field.enter("-80");
    findings.expect(kerning_of(marked) == "1:- 2:kern:-80 1:-", "an accented letter gives " + kerning_of(marked));
  });
  send_key(*editor, Qt::Key_Escape);
  Scene column(QStringLiteral("AVAV"), {{4, 60.0}}, true);
  editor = column.open();
  KerningField::use(column, [&](KerningField& field) {
    column.select(1, 1);
    findings.expect(field.shows() == "Metrics (0)", "upright letters in a column show " + field.shows());
    field.enter("150");
    findings.expect(field.shows() == "150, button" && kerning_of(column) == "1:kern:150 3:-",
                    "a column shows " + field.shows() + " and gives " + kerning_of(column));
  });
  send_key(*editor, Qt::Key_Escape);
  Scene path(QStringLiteral("gone"), {{4}});
  CHECK(run_script(path.window,
                   QStringLiteral("const d = app.activeDocument; d.activeLayer.remove();\n"
                                  "d.addTextLayer('AVAV', {font: 'Carlito', size: 60, path: {subpaths: [{closed: false,"
                                  " anchors: [{x: 60, y: 300, outX: 200, outY: 60}, {x: 640, y: 300, inX: 480, inY: 60}]"
                                  "}]}}).name = 'Title';")));
  path.settle();
  editor = path.open();
  KerningField::use(path, [&](KerningField& field) {
    path.select(1, 1);
    findings.expect(field.shows().starts_with("Metrics (-"), "on a path A and V show " + field.shows());
    field.enter("120");
    findings.expect(field.shows() == "120, button" && kerning_of(path) == "1:kern:120 3:-",
                    "on a path the field shows " + field.shows() + " and gives " + kerning_of(path));
  });
  send_key(*editor, Qt::Key_Escape);
  findings.finish();
}

// Selected letters all take the number, and so do the selected layers with no edit open. The field
// shows the first letter's setting, as the panel's other fields do.
void ui_text_kerning_field_is_every_selected_letter() {
  Findings findings;
  const std::vector<Run> mixed{{2, 60.0, 0.0, 0.0, "kern:40"}, {1, 60.0, 0.0, 0.0, "kern:optical"}, {2, 60.0}};
  const std::string as_opened = "2:kern:40 1:kern:optical 2:-";
  Scene scene(QStringLiteral("HHAVA"), mixed);
  auto* editor = scene.open();
  KerningField::use(scene, [&](KerningField& field) {
    const auto expect = [&](const std::string& shown, const std::string& runs, const std::string& what) {
      findings.expect(field.shows() == shown, what + ": the field shows \"" + field.shows() + "\", not \"" + shown + "\"");
      findings.expect(kerning_of(scene) == runs, what + " gives \"" + kerning_of(scene) + "\", not \"" + runs + "\"");
    };
    scene.select(0, 5);
    expect("40, button", as_opened, "all letters");
    // Optical is shown and kept, also by a visit to the field.
    scene.select(2, 3);
    expect("Optical, button", as_opened, "an optical letter");
    scene.select(3, 3);
    expect("Optical, button", as_opened, "the gap after it");
    field.spin.setFocus();
    QTest::keyClick(&field.spin, Qt::Key_Return);
    field.spin.setFocus();
    field.metrics.setFocus();
    scene.settle();
    expect("Optical, button", as_opened, "a visit");
    // A selection that starts with Metrics can still be set back to it.
    scene.select(5, 1);
    expect("40, button", as_opened, "a selection made backward");
    const auto steps = editor->document()->availableUndoSteps();
    scene.select(0, 5);
    field.enter("40");
    expect("40, button", "5:kern:40", "the first letter's number typed again");
    findings.expect(editor->document()->availableUndoSteps() > steps, "a number for all cannot be undone");
    scene.undo();
    findings.expect(kerning_of(scene) == as_opened && editor->textCursor().position() == 5,
                    "Undo gives " + kerning_of(scene) + " with the caret at " +
                        std::to_string(editor->textCursor().position()));
    scene.select(0, 1);
    field.press_metrics();
    scene.select(0, 5);
    expect("Metrics, button", "1:- 1:kern:40 1:kern:optical 2:-", "a selection that starts with Metrics");
    field.press_metrics();
    expect("Metrics", "5:-", "the button for all");
    // A number for the whole text is no setting for what is typed after it.
    field.enter("25");
    editor->setFocus();
    scene.select(5, 5);
    scene.press(Qt::Key_H);
    findings.expect(kerning_of(scene) == "5:kern:25 1:-", "a letter typed at the end gives " + kerning_of(scene));
  });
  send_key(*editor, Qt::Key_Escape);

  // No edit open: the whole layer, one step each, and none where nothing changes.
  Scene layers(QStringLiteral("HHAVA"), mixed);
  MainWindowTestAccess::refresh_layer_ui(layers.window);
  const auto steps = MainWindowTestAccess::active_session_undo_depth(layers.window);
  const auto taken = [&] { return MainWindowTestAccess::active_session_undo_depth(layers.window) - steps; };
  const auto stored = [&layers] {
    layers.open();
    const auto runs = kerning_of(layers);
    send_key(*layers.editor(), Qt::Key_Escape);
    layers.settle();
    return runs;
  };
  KerningField::use(layers, [&](KerningField& field) {
    findings.expect(field.shows() == "40, button", "the layer shows " + field.shows());
    field.spin.setFocus();
    QTest::keyClick(&field.spin, Qt::Key_Return);
    field.metrics.setFocus();
    layers.settle();
    findings.expect(taken() == 0U, "a visit is a history step");
    field.enter("-60");
    findings.expect(field.shows() == "-60, button" && taken() == 1U,
                    "-60 shows " + field.shows() + " after " + std::to_string(taken()) + " steps");
    field.enter("-60");
    findings.expect(taken() == 1U, "-60 typed again is a history step");
  });
  findings.expect(stored() == "5:kern:-60", "-60 for the layer gives " + stored());
  KerningField::use(layers, [&](KerningField& field) {
    field.press_metrics();
    findings.expect(field.shows() == "Metrics" && taken() == 2U,
                    "the button shows " + field.shows() + " after " + std::to_string(taken()) + " steps");
    // No text layer, no setting: the field is not a default for new text.
    layers.document().set_active_layer(layers.document().layers().front().id());
    MainWindowTestAccess::refresh_layer_ui(layers.window);
    layers.settle();
    findings.expect(field.shows() == " (off)", "a pixel layer shows " + field.shows());
  });
  layers.document().set_active_layer(layers.layer().id());
  findings.expect(stored() == "5:-", "the button for the layer gives " + stored());
  findings.finish();
}

// An applied edit states the font's kerning in the gaps before a kerned letter. Setting the kerned
// gap back to Metrics takes those numbers away again; a gap set back beside one that stays kerned is
// stated by the next Apply. Neither moves a letter, and a saved PSD says the same.
void ui_text_kerning_field_back_to_metrics_leaves_no_numbers() {
  Findings findings;
  Scene scene(QStringLiteral("HAVA"), {{4, 100.0}});
  // Where the letters' ink starts and ends.
  const auto picture = [&scene] {
    const auto& layer = scene.layer();
    std::vector<int> edges;
    for (const auto& [from, to] :
         ink_pieces(patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32), false)) {
      edges.push_back(layer.bounds().x + from);
      edges.push_back(layer.bounds().x + to);
    }
    return edges;
  };
  // To the pixel an edge may round to.
  const auto expect_picture = [&](const std::vector<int>& wanted, const std::string& what) {
    const auto edges = picture();
    bool same = !edges.empty() && edges.size() == wanted.size();
    std::string both;
    for (std::size_t index = 0; index < std::min(edges.size(), wanted.size()); ++index) {
      same = same && std::abs(edges[index] - wanted[index]) <= 1;
      both += " " + std::to_string(edges[index]) + " (" + std::to_string(wanted[index]) + ")";
    }
    findings.expect(same, what + both);
  };
  const auto plain = picture();
  int by_font = 0;
  auto* editor = scene.open();
  KerningField::use(scene, [&](KerningField& field) {
    scene.select(2, 2);
    by_font = field.spin.value();
    scene.select(3, 3);
    field.enter("200");
  });
  scene.commit();
  const auto kerned = picture();
  findings.expect(!plain.empty() && !kerned.empty() && kerned.back() - plain.back() > 15, "200 moves nothing");
  const auto stated = "1:- 1:kern:" + std::to_string(by_font) + " 1:kern:200 1:-";
  editor = scene.open();
  KerningField::use(scene, [&](KerningField& field) {
    findings.expect(kerning_of(scene) == stated, "the applied text has " + kerning_of(scene));
    // Beside the kerned gap Metrics holds until the next Apply, which states it again.
    scene.select(2, 2);
    findings.expect(field.shows() == std::to_string(by_font) + ", button", "the stated gap shows " + field.shows());
    field.press_metrics();
    findings.expect(field.shows() == "Metrics (" + std::to_string(by_font) + ")", "set back it shows " + field.shows());
  });
  scene.commit();
  expect_picture(kerned, "Metrics beside a kerned gap moves letters:");
  editor = scene.open();
  KerningField::use(scene, [&](KerningField& field) {
    findings.expect(kerning_of(scene) == stated, "applied again the text has " + kerning_of(scene));
    scene.select(3, 3);
    field.press_metrics();
    findings.expect(kerning_of(scene) == "4:-", "the kerned gap set back leaves " + kerning_of(scene));
    scene.undo();
    findings.expect(kerning_of(scene) == stated, "its Undo gives " + kerning_of(scene));
    // The same through a selection.
    scene.select(2, 4);
    field.press_metrics();
    findings.expect(kerning_of(scene) == "4:-", "the selected letters set back leave " + kerning_of(scene));
  });
  scene.commit();
  expect_picture(plain, "Metrics again does not look as at first:");

  // A number beside it that is the user's own stays.
  editor = scene.open();
  KerningField::use(scene, [&](KerningField& field) {
    scene.select(2, 2);
    field.enter("-5");
    scene.select(3, 3);
    field.enter("70");
    field.press_metrics();
    findings.expect(kerning_of(scene) == "1:- 1:kern:-5 2:-", "the user's own number becomes " + kerning_of(scene));
    scene.select(3, 3);
    field.enter("-240");
  });
  scene.commit();
  const QString path = QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("text-kerning-field.psd"));
  ensure_artifact_dir();
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.saveAs('%1'); app.open('%1');").arg(path)));
  scene.canvas = require_canvas(scene.window);
  scene.settle();
  editor = scene.open();
  KerningField::use(scene, [&](KerningField& field) {
    scene.select(3, 3);
    findings.expect(field.shows() == "-240, button", "the reopened PSD shows " + field.shows());
    scene.select(2, 2);
    findings.expect(field.shows() == "-5, button", "the reopened PSD shows " + field.shows() + " before it");
  });
  send_key(*editor, Qt::Key_Escape);
  findings.finish();
}

// The row is whole in every language, in the dark and the light scheme, and a number typed over the word
// is read there too.
void ui_text_kerning_field_fits_the_panel_in_every_language() {
  Findings findings;
  auto& languages = patchy::ui::LocalizationManager::instance();
  auto& theme = patchy::ui::ThemeManager::instance();
  const auto scheme = theme.preference();
  const auto restore = qScopeGuard([&] {
    (void)languages.set_language(QStringLiteral("en"), false);
    theme.set_preference(scheme, false);
  });
  Scene scene(QStringLiteral("HAVA"), {{4, 100.0}});
  auto* editor = scene.open();
  int index = 0;
  for (const auto* code : {"en", "ar", "de", "es", "fr", "he", "it", "ja", "ko", "pl", "pt_BR", "ru", "uk", "zh_CN",
                           "zh_TW"}) {
    const auto name = std::string(code);
    CHECK(languages.set_language(QLatin1String(code), false));
    theme.set_preference(index++ % 2 == 0 ? patchy::ui::ColorSchemePreference::Dark
                                          : patchy::ui::ColorSchemePreference::Light,
                         false);
    scene.select(2, 2);
    KerningField::use(scene, [&](KerningField& field) {
      auto* line = field.spin.findChild<QLineEdit*>();
      auto* dialog = field.spin.window();
      CHECK(line != nullptr && dialog != nullptr);
      const auto word = field.spin.text();
      const auto by_font = field.spin.value();
      findings.expect(by_font < 0 && word.contains(QString::number(by_font)) &&
                          word.startsWith(QStringLiteral("Metrics")) == (name == "en"),
                      name + " shows " + word.toStdString());
      const auto text_width = line->fontMetrics().horizontalAdvance(word) + 4;
      findings.expect(text_width <= line->width(), name + ": the word needs " + std::to_string(text_width) + " px of " +
                                                       std::to_string(line->width()));
      findings.expect(field.metrics.sizeHint().width() <= field.metrics.width(), name + ": the button is cut");
      const auto* tracking = dialog->findChild<QSpinBox*>(QStringLiteral("textCharacterTrackingSpin"));
      CHECK(tracking != nullptr);
      findings.expect(std::abs(field.spin.height() - tracking->height()) <= 1,
                      name + ": the field is " + std::to_string(field.spin.height()) + " px high, Tracking " +
                          std::to_string(tracking->height()));
      auto* form = qobject_cast<QFormLayout*>(dialog->layout());
      CHECK(form != nullptr);
      const auto wide = form->minimumSize().width();
      form->setRowVisible(field.metrics.parentWidget(), false);
      const auto without = form->minimumSize().width();
      form->setRowVisible(field.metrics.parentWidget(), true);
      scene.settle();
      std::printf("  %s: word %d of %d px, panel %d, %d without the row\n", code, text_width, line->width(), wide, without);
      // Japanese has the longest words beside the shortest labels.
      findings.expect(wide <= std::max(without, 320),
                      name + ": the row makes the panel " + std::to_string(wide - without) + " px wider");
      save_widget_artifact("text_kerning_field_" + name, *dialog);
      // In front of the word, as after a click that placed the caret there.
      field.spin.setFocus();
      line->setCursorPosition(static_cast<int>(word.size()));
      for (int key = 0; key < 9; ++key) {
        QTest::keyClick(line, Qt::Key_Backspace);
      }
      QTest::keyClicks(line, "75");
      QTest::keyClick(line, Qt::Key_Return);
      scene.settle();
      findings.expect(field.spin.text() == QStringLiteral("75"), name + ": 75 typed after the word shows " +
                                                                     field.spin.text().toStdString());
      field.press_metrics();
      findings.expect(field.spin.text() == word, name + ": back to Metrics shows " + field.spin.text().toStdString());
    });
  }
  send_key(*editor, Qt::Key_Escape);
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

// The baseline keys: what they draw, in a line and in a column, in points at any resolution, with the
// Character panel's field following them, and nothing left behind after as many steps back.
void ui_text_baseline_shift_keys_raise_the_letters() {
  Findings findings;
  const bool mac = patchy::ui::current_text_key_platform() == TextKeyPlatform::MacOS;
  for (const bool vertical : {false, true}) {
    const auto where = std::string(vertical ? "a column" : "a line");
    const int up = vertical ? Qt::Key_Right : Qt::Key_Up;
    const int down = vertical ? Qt::Key_Left : Qt::Key_Down;
    Scene scene(QStringLiteral("HHHH"), {{4, 60.0}}, vertical);
    scene.document().print_settings().horizontal_ppi = 144.0;  // a point is two pixels
    scene.document().print_settings().vertical_ppi = 144.0;
    // How far the last two letters stand off the first two, across the text.
    const auto offset = [&scene, vertical] {
      const auto& layer = scene.layer();
      const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
      const auto letters = ink_pieces(image, vertical);
      CHECK(letters.size() == 4U);
      const auto edge = [&](const std::pair<int, int>& letter) {
        const auto one = vertical ? image.copy(0, letter.first, image.width(), letter.second - letter.first)
                                  : image.copy(letter.first, 0, letter.second - letter.first, image.height());
        return ink_pieces(one, !vertical).front().first;
      };
      return vertical ? edge(letters[3]) - edge(letters[0]) : edge(letters[0]) - edge(letters[3]);
    };
    findings.expect(offset() == 0, where + " starts " + std::to_string(offset()) + " px apart");

    scene.open();
    scene.select(2, 4);
    if (mac) {
      for (int press = 0; press < 5; ++press) {
        scene.press(up, kBaseline);
      }
    } else {
      scene.press(up, kCtrlAltShift);
    }
    const std::vector<Run> raised{{2, 60.0}, {2, 60.0, 0.0, 0.0, "-", 10.0}};
    findings.expect(scene.runs() == raised, where + " raised by 5 gives " + text_of(scene.runs()));
    // The editor draws from Qt's own offset, a percentage of the font's height.
    const auto format = scene.editor()->textCursor().charFormat();
    const auto drawn = format.baselineOffset() / 100.0 * QFontMetricsF(format.font()).height();
    findings.expect(std::abs(drawn - 10.0) < 0.01, where + " in the editor stands " + std::to_string(drawn) + " px up");
    KerningField::use(scene, [&](KerningField&) {
      auto* dialog = find_top_level_dialog(QStringLiteral("textCharacterDialog"));
      CHECK(dialog != nullptr);
      auto* field = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("textCharacterBaselineShiftSpin"));
      CHECK(field != nullptr);
      findings.expect(std::abs(field->value() - 5.0) < 0.005, where + ": the field shows " + std::to_string(field->value()));
      scene.press(up, kBaseline);
      findings.expect(std::abs(field->value() - 6.0) < 0.005,
                      where + ": after a step the field shows " + std::to_string(field->value()));
    });
    scene.press(down, kBaseline);
    scene.commit();
    // Qt draws a line of Patchy's own layout and can round the offset down by a pixel.
    findings.expect(std::abs(offset() - 10) <= (vertical ? 0 : 1), where + " is drawn " + std::to_string(offset()) + " px apart, not 10");

    scene.open();
    scene.select(2, 4);
    for (int press = 0; press < 5; ++press) {
      scene.press(down, kBaseline);
    }
    findings.expect(scene.runs() == std::vector<Run>{{4, 60.0}}, where + " lowered again gives " + text_of(scene.runs()));
    for (auto block = scene.editor()->document()->begin(); block.isValid(); block = block.next()) {
      for (auto part = block.begin(); !part.atEnd(); ++part) {
        const auto left = part.fragment().charFormat().property(patchy::ui::kTextBaselineShiftFormatProperty).toDouble();
        findings.expect(left == 0.0, where + " keeps a shift of " + std::to_string(left));
      }
    }
    // With nothing selected it is the whole text, as in the panel.
    scene.select(1, 1);
    scene.press(up, kBaseline);
    findings.expect(scene.runs() == std::vector<Run>{{4, 60.0, 0.0, 0.0, "-", 2.0}},
                    where + " with a caret gives " + text_of(scene.runs()));
    findings.expect(scene.editor()->toPlainText() == QStringLiteral("HHHH") &&
                        !scene.editor()->textCursor().hasSelection(),
                    where + ": the keys select or type");
    send_key(*scene.editor(), Qt::Key_Escape);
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
      {Qt::Key_Right, kSpacing}, {Qt::Key_Up, kLeading}, {Qt::Key_Down, kLeading},
      {Qt::Key_Left, kSpacingLarge}, {Qt::Key_Right, kSpacingLarge}, {Qt::Key_Up, kBaseline},
      {Qt::Key_Down, kBaseline}, {Qt::Key_Up, Qt::AltModifier}, {Qt::Key_Down, Qt::AltModifier},
      {Qt::Key_Up, kCtrlAlt}, {Qt::Key_Down, kCtrlAlt}, {Qt::Key_Up, kCtrlAltShift},
      {Qt::Key_Down, kCtrlAltShift}};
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
      {"ui_text_kerning_field_is_the_gap_at_the_caret", ui_text_kerning_field_is_the_gap_at_the_caret},
      {"ui_text_kerning_field_fits_the_panel_in_every_language",
       ui_text_kerning_field_fits_the_panel_in_every_language},
      {"ui_text_kerning_field_is_every_selected_letter", ui_text_kerning_field_is_every_selected_letter},
      {"ui_text_kerning_field_back_to_metrics_leaves_no_numbers",
       ui_text_kerning_field_back_to_metrics_leaves_no_numbers},
      {"ui_text_edit_frame_holds_kerned_and_capital_letters", ui_text_edit_frame_holds_kerned_and_capital_letters},
      {"ui_text_baseline_shift_keys_raise_the_letters", ui_text_baseline_shift_keys_raise_the_letters},
      {"ui_text_edit_keys_leave_application_commands_alone", ui_text_edit_keys_leave_application_commands_alone},
      {"ui_ctrl_enter_edits_the_active_text_layer", ui_ctrl_enter_edits_the_active_text_layer},
      {"ui_text_kerning_matches_photoshop", ui_text_kerning_matches_photoshop},
      {"ui_text_kerning_is_the_same_in_every_kind_of_text", ui_text_kerning_is_the_same_in_every_kind_of_text},
  };
}
