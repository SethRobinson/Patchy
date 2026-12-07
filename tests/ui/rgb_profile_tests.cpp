// RGB profiles in the app (docs/rgb-profiles.md): every reader family converts a Display P3
// file to sRGB on open with an Import Notes entry, the preference keeps the file's profile
// instead or asks for each file, Edit > Convert to Color Profile is one undo step, and
// doc.convertToProfile mirrors it.
#include "color/rgb_profiles.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/pixel_depth.hpp"
#include "formats/avif_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/convert_profile_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/script_engine.hpp"
#include "ui/ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "app_shell_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;
using patchy::test::ui::scripting_support::wait_for_run_end;
using patchy::test::ui::app_shell_support::run_preferences_dialog;

const QString kConvertSetting = QStringLiteral("imports/convertRgbProfilesToSrgb");
const QString kAskSetting = QStringLiteral("imports/askRgbProfileOnOpen");

std::vector<std::uint8_t> display_p3() {
  return patchy::create_rgb_matrix_profile(
      {"Display P3 (test)", 0.3127, 0.3290, 0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.0});
}

QString artifact_dir() {
  const auto dir = QFileInfo(QStringLiteral("test-artifacts/rgb-profiles")).absoluteFilePath();
  QDir().mkpath(dir);
  return dir;
}

void set_convert_setting(bool enabled) {
  auto settings = patchy::ui::app_settings();
  settings.setValue(kConvertSetting, enabled);
  settings.sync();
}

std::array<std::uint8_t, 4> first_pixel(patchy::ui::MainWindow& window) {
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  for (const auto& layer : document.layers()) {
    if (layer.kind() == patchy::LayerKind::Pixel && !layer.pixels().empty()) {
      return patchy::display_rgba8_at(layer.pixels(), 0, 0);
    }
  }
  return {};
}

// An 8x8 (200, 100, 50) document tagged Display P3 written as `name`; `layered` adds a
// half-transparent top layer so PSD and TIFF keep their layers, and `styled` gives that layer
// a drop shadow, whose stored color a profile conversion leaves alone.
QString write_tagged_file(const QString& name, bool layered, std::optional<patchy::BitDepth> depth = std::nullopt,
                          bool styled = false) {
  const auto plain = artifact_dir() + QStringLiteral("/plain.png");
  QImage image(8, 8, QImage::Format_RGB888);
  image.fill(QColor(200, 100, 50));
  CHECK(image.save(plain));
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path(window, plain);
  QApplication::processEvents();
  auto& document = MainWindowTestAccess::document(window);
  if (layered) {
    patchy::PixelBuffer top(8, 8, patchy::PixelFormat::rgba8());
    for (std::int32_t y = 0; y < 8; ++y) {
      for (std::int32_t x = 0; x < 8; ++x) {
        auto* px = top.pixel(x, y);
        px[0] = 20;
        px[1] = 200;
        px[2] = 90;
        px[3] = x < 4 ? 0 : 128;
      }
    }
    document.add_pixel_layer("Top", std::move(top));
    if (styled) {
      document.layers().back().layer_style().drop_shadows.push_back(patchy::LayerDropShadow{});
    }
  }
  if (depth.has_value()) {
    patchy::convert_document_depth(document, *depth);
  }
  document.color_state().embedded_icc_profile = display_p3();
  const auto path = artifact_dir() + QLatin1Char('/') + name;
  QFile::remove(path);
  CHECK(MainWindowTestAccess::save_document_to_path(window, path, patchy::ui::ImageSaveOptions{}));
  return path;
}

struct Opened {
  std::vector<std::uint8_t> profile;
  std::array<std::uint8_t, 4> pixel{};
  QString status;
  patchy::BitDepth depth{patchy::BitDepth::UInt8};
};

// Opens `path` in the test's shared window (a window per open cost most of the test's time).
// The status bar is cleared first so an earlier open's note cannot answer for this one;
// `close_after` closes the tab again so the same path can be opened anew.
Opened open_with(patchy::ui::MainWindow& window, const QString& path, bool convert, bool close_after) {
  set_convert_setting(convert);
  window.statusBar()->clearMessage();
  MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  Opened opened{document.color_state().embedded_icc_profile, first_pixel(window), window.statusBar()->currentMessage(),
                document.color_state().bit_depth};
  if (close_after) {
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
    CHECK(tabs != nullptr && MainWindowTestAccess::close_document_tab(window, tabs->currentIndex()));
    QApplication::processEvents();
  }
  return opened;
}

void ui_open_converts_rgb_profiles_to_srgb() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer notes(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::set_deep_editing_override(true);
  struct Case {
    QString name;
    bool layered;
    std::optional<patchy::BitDepth> depth;
  };
  std::vector<Case> cases{{QStringLiteral("p3.png"), false, std::nullopt},
                          {QStringLiteral("p3.jpg"), false, std::nullopt},
                          {QStringLiteral("p3.tif"), false, std::nullopt},
                          {QStringLiteral("p3.webp"), false, std::nullopt},
                          {QStringLiteral("p3.jxl"), false, std::nullopt},
                          {QStringLiteral("p3-16.png"), false, patchy::BitDepth::UInt16},
                          {QStringLiteral("p3-layers.psd"), true, std::nullopt},
                          {QStringLiteral("p3-layers.psb"), true, std::nullopt},
                          {QStringLiteral("p3-layers.tif"), true, std::nullopt},
                          {QStringLiteral("p3-16.psd"), true, patchy::BitDepth::UInt16}};
  if (patchy::avif::is_available()) {
    cases.push_back({QStringLiteral("p3.avif"), false, std::nullopt});
  }
  patchy::ui::MainWindow window;
  show_window(window);
  for (const auto& test : cases) {
    std::cerr << "  [rgb-profiles] " << test.name.toStdString() << '\n';
    const auto path = write_tagged_file(test.name, test.layered, test.depth);
    // Off: today's behavior, the file's values with its profile.
    const auto kept = open_with(window, path, false, true);
    // JPEG XL hands back a profile libjxl synthesizes from its encoded color space.
    const bool exact_profile = !test.name.endsWith(QStringLiteral(".jxl"));
    CHECK(exact_profile ? kept.profile == display_p3() : patchy::rgb_profile_needs_conversion(kept.profile));
    CHECK(!kept.status.contains(QStringLiteral("Converted from the color profile")));
    // On (the default): converted pixels, no profile, an import note.
    const auto converted = open_with(window, path, true, false);
    CHECK(converted.profile.empty());
    CHECK(converted.status.contains(exact_profile
                                        ? QStringLiteral("Converted from the color profile Display P3 (test) to sRGB")
                                        : QStringLiteral("Converted from the color profile ")));
    CHECK(converted.depth == kept.depth);
    const auto file_transform = patchy::RgbProfileTransform::create(
        kept.profile, {}, patchy::RenderingIntent::RelativeColorimetric, true);
    CHECK(file_transform.has_value());
    if (file_transform.has_value()) {
      const auto expected = file_transform->convert_color(patchy::RgbColor{kept.pixel[0], kept.pixel[1], kept.pixel[2]});
      CHECK(std::abs(converted.pixel[0] - expected.red) <= 2);
      CHECK(std::abs(converted.pixel[1] - expected.green) <= 2);
      CHECK(std::abs(converted.pixel[2] - expected.blue) <= 2);
      CHECK(converted.pixel[0] != kept.pixel[0] || converted.pixel[1] != kept.pixel[1]);
    }
  }
  patchy::set_deep_editing_override(std::nullopt);
}

// Before/after captures for the review card: a color chart in Display P3 opened with the
// preference off (the old behavior: P3 values shown as sRGB) and on (converted, with the
// import note in the status bar). Written to test-artifacts/rgb-profiles.
void ui_rgb_profile_open_captures() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer notes(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  QImage chart(480, 280, QImage::Format_RGB888);
  for (int y = 0; y < 100; ++y) {
    for (int x = 0; x < chart.width(); ++x) {
      const double s = x / double(chart.width() - 1);
      const double t = y / 99.0;
      chart.setPixelColor(x, y, QColor(std::min(255, int(30 + 225 * s * (0.6 + 0.4 * t))),
                                       std::min(255, int(90 + 120 * (1 - s) * (1 - t) + 40 * t)),
                                       std::min(255, int(220 * (1 - s) + 35 * s))));
    }
  }
  const std::array<QColor, 8> patches{QColor(255, 0, 0),   QColor(255, 140, 0), QColor(255, 230, 0),
                                      QColor(0, 200, 60),  QColor(0, 190, 230), QColor(30, 60, 255),
                                      QColor(200, 0, 200), QColor(255, 80, 140)};
  for (int y = 100; y < 280; ++y) {
    for (int x = 0; x < chart.width(); ++x) {
      chart.setPixelColor(x, y, y < 200 ? patches[static_cast<std::size_t>(x * 8 / chart.width())]
                                        : QColor::fromRgb(x * 255 / (chart.width() - 1), x * 255 / (chart.width() - 1),
                                                          x * 255 / (chart.width() - 1)));
    }
  }
  const auto plain = artifact_dir() + QStringLiteral("/chart-srgb.png");
  CHECK(chart.save(plain));
  const auto tagged = artifact_dir() + QStringLiteral("/chart-display-p3.jpg");
  {
    set_convert_setting(false);
    patchy::ui::MainWindow window;
    show_window(window);
    MainWindowTestAccess::open_document_path(window, plain);
    QApplication::processEvents();
    CHECK(patchy::convert_document_rgb_profile(MainWindowTestAccess::document(window), display_p3(),
                                               patchy::RenderingIntent::RelativeColorimetric, true)
              .has_value());
    QFile::remove(tagged);
    CHECK(MainWindowTestAccess::save_document_to_path(window, tagged, patchy::ui::ImageSaveOptions{}));
  }
  for (const bool convert : {false, true}) {
    set_convert_setting(convert);
    patchy::ui::MainWindow window;
    window.resize(1000, 640);
    show_window(window);
    MainWindowTestAccess::open_document_path(window, tagged);
    QApplication::processEvents();
    CHECK(window.grab().save(artifact_dir() + (convert ? QStringLiteral("/after-open-converted.png")
                                                        : QStringLiteral("/before-open-kept.png"))));
  }
}

// What the open's question for a file in another RGB profile showed, when it came up.
struct RgbQuestion {
  bool seen{false};
  QString summary;
  QString details;
  QString convert_button;
  QString keep_button;
  // The sentence about stored colors; empty when the dialog has none.
  QString stored_colors;
  int intent{-1};
  bool black_point{false};
  QString dont_ask_text;
};

// Opens `path` interactively and answers the question with the button named `button` (an
// empty name cancels it). `dont_ask` ticks "Don't ask again" first and `capture` saves the
// dialog under test-artifacts/rgb-profiles.
RgbQuestion open_answering_rgb_question(patchy::ui::MainWindow& window, const QString& path, const QString& button,
                                        bool dont_ask = false, const QString& capture = QString()) {
  RgbQuestion question;
  QTimer poll;
  poll.setInterval(20);
  QObject::connect(&poll, &QTimer::timeout, guarded([&question, button, dont_ask, capture] {
    auto* dialog = find_top_level_dialog(QStringLiteral("rgbProfileOpenDialog"));
    if (dialog == nullptr || !dialog->isVisible() || question.seen) {
      return;
    }
    question.seen = true;
    if (const auto* summary = dialog->findChild<QLabel*>(QStringLiteral("rgbProfileOpenSummary"))) {
      question.summary = summary->text();
    }
    if (const auto* details = dialog->findChild<QLabel*>(QStringLiteral("rgbProfileOpenDetails"))) {
      question.details = details->text();
    }
    if (const auto* note = dialog->findChild<QLabel*>(QStringLiteral("rgbProfileOpenStoredColorsNote"))) {
      question.stored_colors = note->text();
    }
    if (const auto* convert = dialog->findChild<QPushButton*>(QStringLiteral("rgbProfileOpenConvertButton"))) {
      question.convert_button = convert->text();
    }
    if (const auto* keep = dialog->findChild<QPushButton*>(QStringLiteral("rgbProfileOpenKeepButton"))) {
      question.keep_button = keep->text();
    }
    if (const auto* intent = dialog->findChild<QComboBox*>(QStringLiteral("rgbProfileOpenIntentCombo"))) {
      question.intent = intent->currentData().toInt();
    }
    if (const auto* black_point = dialog->findChild<QCheckBox*>(QStringLiteral("rgbProfileOpenBlackPointCheck"))) {
      question.black_point = black_point->isChecked();
    }
    auto* dont_ask_check = dialog->findChild<QCheckBox*>(QStringLiteral("rgbProfileOpenDontAskCheck"));
    if (dont_ask_check != nullptr) {
      question.dont_ask_text = dont_ask_check->text();
      dont_ask_check->setChecked(dont_ask);
    }
    if (!capture.isEmpty()) {
      (void)artifact_dir();
      save_widget_artifact("rgb-profiles/" + capture.toStdString(), *dialog);
    }
    if (button.isEmpty()) {
      dialog->reject();
      return;
    }
    if (auto* target = dialog->findChild<QPushButton*>(button)) {
      target->click();
    } else {
      patchy::test::report_failure("the color profile question has no such button");
      dialog->reject();
    }
  }));
  poll.start();
  window.statusBar()->clearMessage();
  MainWindowTestAccess::open_document_path(window, path);
  for (int turn = 0; turn < 10; ++turn) {
    QApplication::processEvents();
  }
  poll.stop();
  return question;
}

// "Ask every time" (GitHub issue 779): an interactive open of a file in another RGB profile
// names the profile and offers Convert to sRGB or Keep Profile. Keep leaves values and tag,
// Convert converts without repeating itself in Import Notes, Cancel opens nothing, and
// "Don't ask again" stores the answer. An sRGB file and a script's open are never asked.
void ui_open_asks_about_rgb_profiles() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer restore_ask(kAskSetting);
  SettingsValueRestorer notes(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  using patchy::ui::RgbProfileOpenChoice;
  const auto path = write_tagged_file(QStringLiteral("p3-ask.png"), false);
  const auto plain = artifact_dir() + QStringLiteral("/plain.png");  // sRGB, written above
  const auto keep_button = QStringLiteral("rgbProfileOpenKeepButton");
  const auto convert_button = QStringLiteral("rgbProfileOpenConvertButton");
  patchy::ui::set_stored_rgb_profile_open_choice(RgbProfileOpenChoice::Ask);
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto profile = [&window] {
    return std::as_const(MainWindowTestAccess::document(window)).color_state().embedded_icc_profile;
  };
  const auto session_notes = [&window] {
    return MainWindowTestAccess::active_session_import_notes(window).join(QLatin1Char('\n'));
  };
  const auto converted_note = QStringLiteral("Converted from the color profile");

  // Keep Profile: the file's values and tag, as the Keep choice opens it.
  auto question = open_answering_rgb_question(window, path, keep_button, false, QStringLiteral("ask-dialog"));
  CHECK(question.seen);
  // The file and its profile are named in quotes, and the explanation names each button by
  // the button's own text.
  CHECK(question.summary.contains(QStringLiteral("'p3-ask.png' uses the color profile 'Display P3 (test)'.")));
  CHECK(question.convert_button == QStringLiteral("Convert to sRGB"));
  CHECK(question.keep_button == QStringLiteral("Keep Profile"));
  CHECK(question.details.contains(QStringLiteral("Click '%1' to make the colors look right").arg(question.convert_button)));
  CHECK(question.details.contains(QStringLiteral("Click '%1' to leave the file's color values").arg(question.keep_button)));
  CHECK(question.intent == static_cast<int>(patchy::RenderingIntent::RelativeColorimetric));
  CHECK(question.black_point);
  CHECK(question.dont_ask_text.contains(QStringLiteral("Preferences > Application")));
  CHECK(question.stored_colors.isEmpty());  // a flat image has no stored colors to mention
  CHECK(profile() == display_p3());
  const auto kept_pixel = first_pixel(window);
  CHECK(!session_notes().contains(converted_note));

  // Convert to sRGB: converted pixels, no tag, and Import Notes does not repeat the answer.
  question = open_answering_rgb_question(window, path, convert_button);
  CHECK(question.seen);
  CHECK(profile().empty());
  const auto transform =
      patchy::RgbProfileTransform::create(display_p3(), {}, patchy::RenderingIntent::RelativeColorimetric, true);
  CHECK(transform.has_value());
  if (transform.has_value()) {
    const auto expected = transform->convert_color(patchy::RgbColor{kept_pixel[0], kept_pixel[1], kept_pixel[2]});
    const auto converted = first_pixel(window);
    CHECK(std::abs(converted[0] - expected.red) <= 2);
    CHECK(std::abs(converted[1] - expected.green) <= 2);
    CHECK(std::abs(converted[2] - expected.blue) <= 2);
    CHECK(converted[0] != kept_pixel[0] || converted[1] != kept_pixel[1]);
  }
  CHECK(!session_notes().contains(converted_note));
  CHECK(!window.statusBar()->currentMessage().contains(converted_note));

  // Cancel: nothing opens.
  const auto open_tabs = tabs != nullptr ? tabs->count() : 0;
  question = open_answering_rgb_question(window, path, QString());
  CHECK(question.seen);
  CHECK(tabs != nullptr && tabs->count() == open_tabs);

  // An sRGB file has nothing to ask.
  question = open_answering_rgb_question(window, plain, keep_button);
  CHECK(!question.seen);

  // A script's open is never asked: it converts, and its notes say so.
  bool scripted_seen = false;
  QTimer scripted_poll;
  scripted_poll.setInterval(20);
  QObject::connect(&scripted_poll, &QTimer::timeout, [&scripted_seen] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("rgbProfileOpenDialog"))) {
      scripted_seen = true;
      dialog->reject();
    }
  });
  scripted_poll.start();
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("rgb-profile-ask");
  options.args = QStringList{QStringLiteral("file=") + path};
  (void)host.run_source(QStringLiteral(R"JS(
    var d = app.open(patchy.args.file);
    if (d.colorProfile !== 'sRGB IEC61966-2.1') throw Error('profile ' + d.colorProfile);
  )JS"),
                        std::move(options));
  wait_for_run_end(host);
  scripted_poll.stop();
  if (host.last_run_had_error()) {
    for (const auto& line : host.message_backlog()) std::cerr << line.toStdString() << '\n';
  }
  CHECK(!host.last_run_had_error());
  CHECK(!scripted_seen);
  CHECK(session_notes().contains(QStringLiteral("Converted from the color profile Display P3 (test) to sRGB")));

  // "Don't ask again" with Keep Profile stores Keep: the next open keeps without asking.
  question = open_answering_rgb_question(window, path, keep_button, /*dont_ask=*/true);
  CHECK(question.seen);
  CHECK(patchy::ui::stored_rgb_profile_open_choice() == RgbProfileOpenChoice::Keep);
  question = open_answering_rgb_question(window, path, keep_button);
  CHECK(!question.seen);
  CHECK(profile() == display_p3());

  // With Convert to sRGB it stores Convert: the next open converts and notes it, as before.
  patchy::ui::set_stored_rgb_profile_open_choice(RgbProfileOpenChoice::Ask);
  question = open_answering_rgb_question(window, path, convert_button, /*dont_ask=*/true);
  CHECK(question.seen);
  CHECK(patchy::ui::stored_rgb_profile_open_choice() == RgbProfileOpenChoice::Convert);
  question = open_answering_rgb_question(window, path, convert_button);
  CHECK(!question.seen);
  CHECK(profile().empty());
  CHECK(session_notes().contains(QStringLiteral("Converted from the color profile Display P3 (test) to sRGB")));
}

// A file with text, shape, fill or adjustment layers or layer styles (GitHub issue 779): the
// question says their stored colors stay, so Import Notes does not say it afterwards. With
// Convert as the setting there is no question and both notes show, as before.
void ui_rgb_profile_question_says_stored_colors_stay() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer restore_ask(kAskSetting);
  SettingsValueRestorer notes(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  using patchy::ui::RgbProfileOpenChoice;
  const auto path = write_tagged_file(QStringLiteral("p3-stored-colors.psd"), true, std::nullopt, /*styled=*/true);
  const auto stored_note = QStringLiteral("keep their values from the file");
  const auto converted_note = QStringLiteral("Converted from the color profile");
  patchy::ui::MainWindow window;
  show_window(window);
  const auto session_notes = [&window] {
    return MainWindowTestAccess::active_session_import_notes(window).join(QLatin1Char('\n'));
  };
  const auto profile = [&window] {
    return std::as_const(MainWindowTestAccess::document(window)).color_state().embedded_icc_profile;
  };

  patchy::ui::set_stored_rgb_profile_open_choice(RgbProfileOpenChoice::Ask);
  auto question = open_answering_rgb_question(window, path, QStringLiteral("rgbProfileOpenConvertButton"), false,
                                              QStringLiteral("ask-dialog-stored-colors"));
  CHECK(question.seen);
  CHECK(question.stored_colors.contains(QStringLiteral("text, shape, fill or adjustment layers or layer styles")));
  CHECK(question.stored_colors.contains(
      QStringLiteral("'%1' converts only the pixels").arg(question.convert_button)));
  CHECK(profile().empty());
  CHECK(!session_notes().contains(stored_note));
  CHECK(!session_notes().contains(converted_note));
  CHECK(!window.statusBar()->currentMessage().contains(stored_note));

  // Keep Profile: nothing was converted, so nothing is noted either.
  question = open_answering_rgb_question(window, path, QStringLiteral("rgbProfileOpenKeepButton"));
  CHECK(question.seen && !question.stored_colors.isEmpty());
  CHECK(profile() == display_p3());
  CHECK(!session_notes().contains(stored_note));

  // Convert as the setting: no question, so Import Notes says both lines.
  patchy::ui::set_stored_rgb_profile_open_choice(RgbProfileOpenChoice::Convert);
  question = open_answering_rgb_question(window, path, QStringLiteral("rgbProfileOpenConvertButton"));
  CHECK(!question.seen);
  CHECK(profile().empty());
  CHECK(session_notes().contains(converted_note));
  CHECK(session_notes().contains(stored_note));
}

// The question's buttons read Convert to sRGB, Keep Profile, Cancel from left to right, the
// order its explanation names them in, under every button layout Qt uses (Windows, macOS, KDE,
// GNOME, Android). GitHub issue 779: KDE showed Keep Profile first. Enter still means Convert.
void ui_rgb_profile_question_buttons_follow_the_sentence_order() {
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&saw_dialog] {
    auto* dialog = find_top_level_dialog(QStringLiteral("rgbProfileOpenDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    saw_dialog = true;
    auto* box = dialog->findChild<QDialogButtonBox*>(QStringLiteral("rgbProfileOpenButtons"));
    auto* convert = dialog->findChild<QPushButton*>(QStringLiteral("rgbProfileOpenConvertButton"));
    auto* keep = dialog->findChild<QPushButton*>(QStringLiteral("rgbProfileOpenKeepButton"));
    auto* cancel = box != nullptr ? box->button(QDialogButtonBox::Cancel) : nullptr;
    if (box == nullptr || convert == nullptr || keep == nullptr || cancel == nullptr) {
      patchy::test::report_failure("the color profile question lacks its button row");
      dialog->reject();
      return;
    }
    const auto details = dialog->findChild<QLabel*>(QStringLiteral("rgbProfileOpenDetails"));
    if (details != nullptr) {
      // The sentences name Convert first, then Keep.
      const auto text = details->text();
      if (!(text.indexOf(convert->text()) >= 0 && text.indexOf(convert->text()) < text.indexOf(keep->text()))) {
        patchy::test::report_failure("the explanation does not name Convert to sRGB before Keep Profile");
      }
    }
    // QDialogButtonBox::ButtonLayout: WinLayout 0, MacLayout 1, KdeLayout 2, GnomeLayout 3, AndroidLayout 5.
    for (const int button_layout : {0, 1, 2, 3, 5}) {
      box->setStyleSheet(QStringLiteral("QDialogButtonBox { button-layout: %1; }").arg(button_layout));
      QApplication::processEvents();
      const int convert_x = convert->mapTo(dialog, QPoint(0, 0)).x();
      const int keep_x = keep->mapTo(dialog, QPoint(0, 0)).x();
      const int cancel_x = cancel->mapTo(dialog, QPoint(0, 0)).x();
      if (!(convert_x < keep_x && keep_x < cancel_x)) {
        patchy::test::report_failure("button layout " + std::to_string(button_layout) + ": the buttons are at x " +
                                     std::to_string(convert_x) + " (Convert), " + std::to_string(keep_x) +
                                     " (Keep), " + std::to_string(cancel_x) + " (Cancel)");
      }
      if (!(convert->isDefault() && !keep->isDefault())) {
        patchy::test::report_failure("button layout " + std::to_string(button_layout) +
                                     ": Convert to sRGB is not the default button");
      }
      if (convert->width() != keep->width() || keep->width() != cancel->width()) {
        patchy::test::report_failure("button layout " + std::to_string(button_layout) +
                                     ": the three buttons differ in width");
      }
      if (button_layout == 2) {
        // For the review card: the row as KDE lays it out, where Keep Profile used to come first.
        (void)artifact_dir();
        save_widget_artifact("rgb-profiles/ask-dialog-kde-button-order", *dialog);
      }
    }
    box->setStyleSheet(QString());
    QApplication::processEvents();
    // Enter presses the default button, which is Convert.
    send_key(*dialog, Qt::Key_Return);
  }));
  const auto answer = patchy::ui::ask_rgb_profile_on_open(nullptr, QStringLiteral("photo.jpg"),
                                                          QStringLiteral("Display P3"), /*stored_colors_stay=*/true);
  CHECK(saw_dialog);
  CHECK(answer.has_value() && answer->convert);

  // Escape cancels.
  QTimer::singleShot(0, guarded([] {
    auto* dialog = find_top_level_dialog(QStringLiteral("rgbProfileOpenDialog"));
    CHECK(dialog != nullptr);
    if (dialog != nullptr) {
      send_key(*dialog, Qt::Key_Escape);
    }
  }));
  CHECK(!patchy::ui::ask_rgb_profile_on_open(nullptr, QStringLiteral("photo.jpg"), QStringLiteral("Display P3"))
             .has_value());
}

// Capture for the review card (GitHub issue 779): the Application page's row for files in
// another RGB profile, closed and with its list open, written to test-artifacts/rgb-profiles.
void ui_rgb_profile_open_choice_captures() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer restore_ask(kAskSetting);
  patchy::ui::app_settings().remove(kConvertSetting);
  patchy::ui::app_settings().remove(kAskSetting);
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesRgbProfileOpenCombo"));
    CHECK(combo != nullptr);
    if (combo == nullptr) {
      return;
    }
    QWidget* row = combo;
    CHECK(select_preferences_page(dialog, QStringLiteral("Application")));
    dialog.resize(std::max(dialog.width(), 900), dialog.height());
    for (auto* parent = row->parentWidget(); parent != nullptr; parent = parent->parentWidget()) {
      if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
        scroll->ensureWidgetVisible(row, 50, 150);
        break;
      }
    }
    QApplication::processEvents();
    (void)artifact_dir();
    save_widget_artifact("rgb-profiles/preferences-rgb-profile-open", dialog);
    combo->showPopup();
    QApplication::processEvents();
    if (auto* view = combo->view(); view != nullptr && view->isVisible()) {
      // The list painted where it opened over the dialog. Qt's popup container around it is
      // an unthemed native frame, so only the themed list is drawn.
      auto shot = dialog.grab().toImage();
      const auto list = view->grab().toImage();
      QPainter painter(&shot);
      painter.drawImage(dialog.mapFromGlobal(view->mapToGlobal(QPoint(0, 0))), list);
      painter.end();
      save_image_artifact("rgb-profiles/preferences-rgb-profile-open-choices", shot);
    } else {
      patchy::test::report_failure("the RGB profile list did not open");
    }
    combo->hidePopup();
    QApplication::processEvents();
  });
}

// The preference (GitHub issue 779): Convert to sRGB, Keep the file's profile or Ask every
// time. The key that was the check box keeps its meaning, so an old settings file shows the
// same choice; Ask is a second key, and storing it also stores Convert for opens that cannot
// ask. An untouched row writes nothing.
void ui_preferences_rgb_profile_open_choice() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer restore_ask(kAskSetting);
  using patchy::ui::RgbProfileOpenChoice;
  const auto stored = [] { return patchy::ui::stored_rgb_profile_open_choice(); };
  const auto has = [](const QString& key) { return patchy::ui::app_settings().contains(key); };
  const auto flag = [](const QString& key, bool fallback) {
    return patchy::ui::app_settings().value(key, fallback).toBool();
  };
  patchy::ui::app_settings().remove(kConvertSetting);
  patchy::ui::app_settings().remove(kAskSetting);
  CHECK(stored() == RgbProfileOpenChoice::Convert);
  CHECK(patchy::ui::stored_convert_rgb_profiles_on_open());
  patchy::ui::app_settings().setValue(kConvertSetting, false);
  CHECK(stored() == RgbProfileOpenChoice::Keep);
  CHECK(!patchy::ui::stored_convert_rgb_profiles_on_open());
  patchy::ui::app_settings().setValue(kConvertSetting, true);
  CHECK(stored() == RgbProfileOpenChoice::Convert);
  patchy::ui::app_settings().setValue(kAskSetting, true);
  CHECK(stored() == RgbProfileOpenChoice::Ask);
  patchy::ui::app_settings().remove(kConvertSetting);
  patchy::ui::app_settings().remove(kAskSetting);

  patchy::ui::MainWindow window;
  show_window(window);
  // Opens Preferences, checks the row shows `expected`, picks `pick` when given, presses OK.
  const auto run = [&window](RgbProfileOpenChoice expected, std::optional<RgbProfileOpenChoice> pick) {
    run_preferences_dialog(window, /*accept=*/true, [expected, pick](QDialog& dialog) {
      auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesRgbProfileOpenCombo"));
      CHECK(combo != nullptr);
      if (combo == nullptr) {
        return;
      }
      CHECK(combo->count() == 3);
      CHECK(combo->currentData().toInt() == static_cast<int>(expected));
      CHECK(!combo->toolTip().isEmpty());
      if (pick.has_value()) {
        combo->setCurrentIndex(combo->findData(static_cast<int>(*pick)));
      }
    });
  };
  // Convert by default; OK with the row untouched stores neither key.
  run(RgbProfileOpenChoice::Convert, std::nullopt);
  CHECK(!has(kConvertSetting) && !has(kAskSetting));
  run(RgbProfileOpenChoice::Convert, RgbProfileOpenChoice::Keep);
  CHECK(!flag(kConvertSetting, true) && !flag(kAskSetting, true));
  CHECK(stored() == RgbProfileOpenChoice::Keep);
  // Ask also stores Convert: what a script's open does while the question is on.
  run(RgbProfileOpenChoice::Keep, RgbProfileOpenChoice::Ask);
  CHECK(flag(kAskSetting, false) && flag(kConvertSetting, false));
  CHECK(stored() == RgbProfileOpenChoice::Ask);
  run(RgbProfileOpenChoice::Ask, RgbProfileOpenChoice::Convert);
  CHECK(!flag(kAskSetting, true) && flag(kConvertSetting, false));
  // A settings file from before the choice, with the check box unticked, shows Keep and stays so.
  patchy::ui::app_settings().remove(kAskSetting);
  patchy::ui::app_settings().setValue(kConvertSetting, false);
  run(RgbProfileOpenChoice::Keep, std::nullopt);
  CHECK(!flag(kConvertSetting, true) && !has(kAskSetting));
}

void ui_convert_to_profile_dialog_converts_and_undoes() {
  SettingsValueRestorer restore(kConvertSetting);
  SettingsValueRestorer destination_setting(QStringLiteral("color/convertProfileDestination"));
  patchy::ui::app_settings().remove(QStringLiteral("color/convertProfileDestination"));
  const auto path = write_tagged_file(QStringLiteral("p3-dialog.png"), false);
  set_convert_setting(false);
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  const auto before = first_pixel(window);
  CHECK(std::as_const(MainWindowTestAccess::document(window)).color_state().embedded_icc_profile == display_p3());

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("convertToProfileDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* source = dialog->findChild<QLabel*>(QStringLiteral("convertToProfileSourceLabel"));
    CHECK(source != nullptr && source->text() == QStringLiteral("Display P3 (test)"));
    auto* destination = dialog->findChild<QComboBox*>(QStringLiteral("convertToProfileDestinationCombo"));
    CHECK(destination != nullptr && destination->currentIndex() == 0);
    CHECK(destination != nullptr && destination->currentText() == QString::fromLatin1(patchy::kSrgbProfileName));
    CHECK(dialog->windowTitle() == QStringLiteral("Convert to Color Profile"));
    // The dialog says where the destination list comes from: sRGB built in, the rest installed.
    auto* sources = dialog->findChild<QLabel*>(QStringLiteral("convertToProfileSourcesNote"));
    CHECK(sources != nullptr && sources->text().contains(QStringLiteral("installed on this computer")));
    auto* intent = dialog->findChild<QComboBox*>(QStringLiteral("convertToProfileIntentCombo"));
    CHECK(intent != nullptr &&
          intent->currentData().toInt() == static_cast<int>(patchy::RenderingIntent::RelativeColorimetric));
    auto* black_point = dialog->findChild<QCheckBox*>(QStringLiteral("convertToProfileBlackPointCheck"));
    CHECK(black_point != nullptr && black_point->isChecked());
    dialog->grab().save(artifact_dir() + QStringLiteral("/convert-to-profile-dialog.png"));
    saw_dialog = true;
    dialog->accept();
  }));
  require_action(window, "editConvertToProfileAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  CHECK(document.color_state().embedded_icc_profile.empty());
  const auto after = first_pixel(window);
  const auto transform =
      patchy::RgbProfileTransform::create(display_p3(), {}, patchy::RenderingIntent::RelativeColorimetric, true);
  CHECK(transform.has_value());
  if (transform.has_value()) {
    const auto expected = transform->convert_color(patchy::RgbColor{before[0], before[1], before[2]});
    CHECK(after[0] == expected.red && after[1] == expected.green && after[2] == expected.blue);
  }
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Converted from Display P3 (test) to")));
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(std::as_const(MainWindowTestAccess::document(window)).color_state().embedded_icc_profile == display_p3());
  CHECK(first_pixel(window) == before);
}

void ui_script_convert_to_profile() {
  SettingsValueRestorer restore(kConvertSetting);
  const auto path = write_tagged_file(QStringLiteral("p3-script.png"), false);
  set_convert_setting(false);
  const auto profile_path = artifact_dir() + QStringLiteral("/display-p3-test.icc");
  {
    const auto bytes = display_p3();
    QFile file(profile_path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("convert-to-profile");
  options.args = QStringList{QStringLiteral("file=") + path, QStringLiteral("icc=") + profile_path};
  (void)host.run_source(QStringLiteral(R"JS(
    var d = app.open(patchy.args.file);
    if (d.colorProfile !== 'Display P3 (test)') throw Error('profile ' + d.colorProfile);
    var red = function () { return new Uint8Array(d.layers[0].getPixels().data)[0]; };
    var before = red();
    var refused = 0;
    try { d.convertToProfile('sRGB', {intent: 'sideways'}); } catch (e) { refused++; }
    try { d.convertToProfile('sRGB', {blackPointCompensation: 'yes'}); } catch (e) { refused++; }
    try { d.convertToProfile(patchy.args.file); } catch (e) { refused++; }
    if (refused !== 3) throw Error('refused ' + refused);
    if (d.colorProfile !== 'Display P3 (test)') throw Error('a refused call converted');
    d.convertToProfile('sRGB');
    if (d.colorProfile !== 'sRGB IEC61966-2.1') throw Error('after ' + d.colorProfile);
    var after = red();
    if (after === before) throw Error('pixels unchanged');
    d.convertToProfile(patchy.args.icc, {intent: 'perceptual', blackPointCompensation: false});
    if (d.colorProfile !== 'Display P3 (test)') throw Error('to file ' + d.colorProfile);
    console.log('done');
  )JS"),
                        std::move(options));
  wait_for_run_end(host);
  if (host.last_run_had_error()) {
    for (const auto& line : host.message_backlog()) std::cerr << line.toStdString() << '\n';
  }
  CHECK(!host.last_run_had_error());
}

}  // namespace

std::vector<patchy::test::TestCase> rgb_profile_ui_tests() {
  return {
      {"ui_open_converts_rgb_profiles_to_srgb", ui_open_converts_rgb_profiles_to_srgb},
      {"ui_rgb_profile_open_captures", ui_rgb_profile_open_captures},
      {"ui_open_asks_about_rgb_profiles", ui_open_asks_about_rgb_profiles},
      {"ui_rgb_profile_question_says_stored_colors_stay", ui_rgb_profile_question_says_stored_colors_stay},
      {"ui_rgb_profile_question_buttons_follow_the_sentence_order",
       ui_rgb_profile_question_buttons_follow_the_sentence_order},
      {"ui_preferences_rgb_profile_open_choice", ui_preferences_rgb_profile_open_choice},
      {"ui_rgb_profile_open_choice_captures", ui_rgb_profile_open_choice_captures},
      {"ui_convert_to_profile_dialog_converts_and_undoes", ui_convert_to_profile_dialog_converts_and_undoes},
      {"ui_script_convert_to_profile", ui_script_convert_to_profile},
  };
}
