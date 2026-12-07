// The text recognition models as a download (docs/ocr-engines.md, "PP-OCR"): the pinned
// file list, what Delete removes, the Download offer in the engine picker and the rows in
// Preferences. Nothing here reaches the network unless PATCHY_TEST_OCR_DOWNLOAD=1 asks for
// it: otherwise the one button that would is never pressed without a stand-in. The two
// "_if_enabled" tests are that request (docs/ocr-engines.md, "PP-OCR"): the real download
// through the real button, and the fallback links.

#include "ai/ocr_model_engine.hpp"
#include "ai/ocr_models.hpp"
#include "ai/segmentation_engine.hpp"
#include "ai/watermark_engine.hpp"
#include "ocr/ocr_fake_engine.hpp"
#include "ocr_page_fixture.hpp"
#include "ocr_test_support.hpp"
#include "test_harness.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/object_selection_model_download.hpp"
#include "ui/ocr_controls.hpp"
#include "ui/ocr_model_download.hpp"
#include "ui/qt_paths.hpp"
#include "ui/recognize_text_dialog.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"

#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

using patchy::ocr::FakeEngineConfig;
using patchy::test::ui::find_top_level_dialog;
using patchy::test::ui::guarded;
using patchy::test::ui::ScopedOcrEngines;
using patchy::test::ui::SettingsGroupRestorer;
using patchy::test::ui::show_window;
using patchy::test::ui::when_dialog_visible;

// Points the engine's downloaded models folder at `folder` for a test, then back at nothing.
struct DownloadedModelsFolder {
  explicit DownloadedModelsFolder(const QString& folder) {
    patchy::ai::set_downloaded_model_directory(patchy::ui::to_filesystem_path(folder));
  }
  ~DownloadedModelsFolder() {
    patchy::ai::release_ocr_models();
    patchy::ai::set_downloaded_model_directory({});
  }
  DownloadedModelsFolder(const DownloadedModelsFolder&) = delete;
  DownloadedModelsFolder& operator=(const DownloadedModelsFolder&) = delete;
};

// A stand-in for every file of the download, one byte each.
void write_stand_ins(const QString& folder) {
  CHECK(QDir().mkpath(folder));
  for (const auto& file : patchy::ui::ocr_model_download_files()) {
    QFile out(QDir(folder).filePath(file.name));
    CHECK(out.open(QIODevice::WriteOnly));
    out.write("x");
  }
}

std::shared_ptr<patchy::ocr::FakeEngine> model_engine_stand_in(bool downloaded) {
  FakeEngineConfig config;
  config.id = "ppocr";
  config.display_name = "PP-OCR";
  config.languages = {{"en", "English"}, {"ja", "Japanese"}};
  if (!downloaded) {
    config.unavailable = patchy::ocr::Unavailable::NotDownloaded;
    config.unavailable_reason = "the text recognition models are not downloaded";
  }
  return patchy::ocr::make_fake_engine(std::move(config));
}

void ui_ocr_model_download_list_is_pinned() {
  const auto& files = patchy::ui::ocr_model_download_files();
  // Every file the engine can use, then the license text: nothing more, nothing missing.
  const auto engine_files = patchy::ai::ocr_model_files();
  CHECK(files.size() == engine_files.size() + 1U);
  CHECK(files.size() == 20);
  for (std::size_t index = 0; index < engine_files.size() && index < files.size(); ++index) {
    CHECK(files[index].name.toStdString() == std::string(engine_files[index]));
  }
  CHECK(files.back().name == QStringLiteral("ppocr_LICENSE.txt"));
  for (const auto& file : files) {
    CHECK(file.size > 0);
    CHECK(file.sha256_hex.size() == 64);
    CHECK(file.sha256_hex == file.sha256_hex.toLower());
    // Patchy's own release first, the publisher's own pinned copy as the fallback.
    CHECK(file.url.toString() ==
          QStringLiteral("https://github.com/SethRobinson/Patchy/releases/download/ai-models-4/") + file.name);
    CHECK(file.fallback_urls.size() == 1);
    if (file.fallback_urls.size() == 1) {
      const auto fallback = file.fallback_urls.front().toString();
      CHECK(fallback.startsWith(QStringLiteral("https://huggingface.co/PaddlePaddle/")) ||
            fallback.startsWith(QStringLiteral("https://raw.githubusercontent.com/PaddlePaddle/PaddleOCR/")));
      // Pinned to a commit, never a moving branch.
      CHECK(!fallback.contains(QStringLiteral("/main/")) && !fallback.contains(QStringLiteral("/master/")));
    }
  }
  CHECK(patchy::ui::ocr_model_download_megabytes() == 100);
  const auto summary = patchy::ui::ocr_model_download_summary();
  CHECK(summary.contains(QStringLiteral("100 MB")));
  CHECK(summary.contains(QStringLiteral("github.com/SethRobinson/Patchy")));
  CHECK(summary.contains(QStringLiteral("ai-models-4")));
}

void ui_ocr_models_delete_removes_only_their_files() {
  QTemporaryDir scratch;
  CHECK(scratch.isValid());
  const auto folder = QDir(scratch.path()).filePath(QStringLiteral("ai-models"));
  CHECK(!patchy::ui::downloaded_ocr_models_present(folder));
  write_stand_ins(folder);
  CHECK(patchy::ui::downloaded_ocr_models_present(folder));
  // The license text is not what makes the models present.
  CHECK(QFile::remove(QDir(folder).filePath(QStringLiteral("ppocr_LICENSE.txt"))));
  CHECK(patchy::ui::downloaded_ocr_models_present(folder));
  CHECK(QFile::remove(QDir(folder).filePath(QStringLiteral("ppocr_korean_rec.yml"))));
  CHECK(!patchy::ui::downloaded_ocr_models_present(folder));

  // Delete takes exactly the listed names; anything else in the folder stays, and so does
  // the folder.
  write_stand_ins(folder);
  const auto other = QDir(folder).filePath(QStringLiteral("someone_elses_model.onnx"));
  {
    QFile keep(other);
    CHECK(keep.open(QIODevice::WriteOnly));
    keep.write("keep");
  }
  QString error;
  CHECK(patchy::ui::delete_downloaded_ocr_models(folder, &error));
  CHECK(error.isEmpty());
  CHECK(QFileInfo(other).isFile());
  for (const auto& file : patchy::ui::ocr_model_download_files()) {
    CHECK(!QFileInfo::exists(QDir(folder).filePath(file.name)));
  }
  // Nothing else left: the folder goes too (a plain rmdir).
  CHECK(QFile::remove(other));
  write_stand_ins(folder);
  CHECK(patchy::ui::delete_downloaded_ocr_models(folder, &error));
  CHECK(!QDir(folder).exists());
  // An unset folder is refused rather than guessed.
  CHECK(!patchy::ui::delete_downloaded_ocr_models(QString(), &error));
  CHECK(!error.isEmpty());
}

void ui_ocr_picker_offers_the_model_download() {
  const SettingsGroupRestorer settings{QStringLiteral("ocr")};
  struct HookReset {
    ~HookReset() { patchy::ui::set_ocr_model_downloader({}); }
  } hook_reset;
  patchy::ui::set_ocr_model_downloader({});

  // Without anything to run the download, the note still explains and no button shows.
  {
    const ScopedOcrEngines engines({model_engine_stand_in(false)});
    bool saw = false;
    when_dialog_visible(QStringLiteral("recognizeTextDialog"), [&saw](QDialog& dialog) {
      auto* note = dialog.findChild<QLabel*>(QStringLiteral("recognizeTextUnavailableNote"));
      auto* download = dialog.findChild<QPushButton*>(QStringLiteral("recognizeTextDownloadButton"));
      CHECK(note != nullptr && download != nullptr);
      if (note != nullptr && download != nullptr) {
        CHECK(note->isVisibleTo(&dialog));
        CHECK(!download->isVisibleTo(&dialog));
        saw = true;
      }
      dialog.reject();
    });
    CHECK(!patchy::ui::request_recognize_text(nullptr, {}).has_value());
    CHECK(saw);
  }

  // With it: the row says it is a download, the note names size, source and license, the
  // languages are there to pick, and OK waits for the models. Download runs the hook once
  // with the dialog as parent; when it succeeds the picker reads the engine again.
  int downloads = 0;
  QWidget* asked_parent = nullptr;
  patchy::ui::set_ocr_model_downloader([&](QWidget* parent) {
    ++downloads;
    asked_parent = parent;
    patchy::ocr::set_engines_for_testing(
        [engine = model_engine_stand_in(true)] { return std::vector<std::shared_ptr<patchy::ocr::Engine>>{engine}; });
    return true;
  });
  {
    const ScopedOcrEngines engines({model_engine_stand_in(false)});
    bool saw = false;
    when_dialog_visible(QStringLiteral("recognizeTextDialog"), [&](QDialog& dialog) {
      auto* engine = dialog.findChild<QComboBox*>(QStringLiteral("recognizeTextEngineCombo"));
      auto* language = dialog.findChild<QComboBox*>(QStringLiteral("recognizeTextLanguageCombo"));
      auto* note = dialog.findChild<QLabel*>(QStringLiteral("recognizeTextUnavailableNote"));
      auto* download = dialog.findChild<QPushButton*>(QStringLiteral("recognizeTextDownloadButton"));
      auto* buttons = dialog.findChild<QDialogButtonBox*>();
      CHECK(engine != nullptr && language != nullptr && note != nullptr && download != nullptr && buttons != nullptr);
      if (engine == nullptr || language == nullptr || note == nullptr || download == nullptr || buttons == nullptr) {
        dialog.reject();
        return;
      }
      CHECK(engine->currentText() == QStringLiteral("PP-OCR (100 MB download)"));
      CHECK(language->count() == 2);
      CHECK(note->text().contains(QStringLiteral("100 MB")));
      CHECK(note->text().contains(QStringLiteral("ai-models-4")));
      CHECK(note->text().contains(QStringLiteral("Apache License 2.0")));
      CHECK(download->isVisibleTo(&dialog));
      CHECK(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
      CHECK(downloads == 0);  // showing the row and the note downloads nothing
      download->click();
      CHECK(downloads == 1);
      CHECK(asked_parent == &dialog);
      CHECK(engine->currentText() == QStringLiteral("PP-OCR"));
      CHECK(!note->isVisibleTo(&dialog));
      CHECK(!download->isVisibleTo(&dialog));
      CHECK(buttons->button(QDialogButtonBox::Ok)->isEnabled());
      saw = true;
      dialog.reject();
    });
    CHECK(!patchy::ui::request_recognize_text(nullptr, {}).has_value());
    CHECK(saw);
  }

  // A built-in engine with no language points at the downloadable one when it is listed.
  {
    FakeEngineConfig bare;
    bare.id = "windows";
    bare.languages.clear();
    bare.unavailable = patchy::ocr::Unavailable::NoLanguages;
    bare.unavailable_reason = "no text recognition language is installed";
    const ScopedOcrEngines engines({patchy::ocr::make_fake_engine(bare), model_engine_stand_in(false)});
    bool saw = false;
    when_dialog_visible(QStringLiteral("recognizeTextDialog"), [&saw](QDialog& dialog) {
      auto* engine = dialog.findChild<QComboBox*>(QStringLiteral("recognizeTextEngineCombo"));
      auto* note = dialog.findChild<QLabel*>(QStringLiteral("recognizeTextUnavailableNote"));
      if (engine != nullptr && note != nullptr) {
        CHECK(engine->count() == 2);
        CHECK(engine->currentData().toString() == QStringLiteral("windows"));
        CHECK(note->text().contains(QStringLiteral("Or pick PP-OCR above")));
        saw = true;
      }
      dialog.reject();
    });
    CHECK(!patchy::ui::request_recognize_text(nullptr, {}).has_value());
    CHECK(saw);
  }
}

void ui_preferences_text_recognition_models_status_and_delete() {
  if (!patchy::ai::ocr_models_supported()) {
    patchy::test::skip(patchy::test::SkipKind::platform, "this build cannot run the text recognition models");
  }
  QTemporaryDir scratch;
  CHECK(scratch.isValid());
  const auto folder = QDir(scratch.path()).filePath(QStringLiteral("ai-models"));
  write_stand_ins(folder);
  const DownloadedModelsFolder pointed(folder);
  patchy::ui::MainWindow window;
  show_window(window);

  // Already there: the main window's download answers without a dialog or a request.
  QString error;
  CHECK(window.download_ocr_models(&error));
  CHECK(error.isEmpty());
  CHECK(find_top_level_dialog(QStringLiteral("ocrModelDownloadDialog")) == nullptr);

  bool saw = false;
  QTimer::singleShot(0, guarded([&saw, &folder] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* status = dialog->findChild<QLabel*>(QStringLiteral("preferencesOcrModelsStatus"));
    auto* download = dialog->findChild<QPushButton*>(QStringLiteral("preferencesDownloadOcrModelsButton"));
    auto* remove = dialog->findChild<QPushButton*>(QStringLiteral("preferencesDeleteOcrModelsButton"));
    CHECK(status != nullptr && download != nullptr && remove != nullptr);
    if (status != nullptr && download != nullptr && remove != nullptr) {
      CHECK(status->text().contains(QStringLiteral("downloaded (100 MB)")));
      CHECK(!download->isEnabled());
      CHECK(remove->isEnabled());
      CHECK(download->toolTip().contains(QStringLiteral("Apache License 2.0")));
      remove->click();
      CHECK(status->text().contains(QStringLiteral("not downloaded")));
      CHECK(status->text().contains(QStringLiteral("ai-models-4")));
      CHECK(download->isEnabled());  // not clicked: it would reach the network
      CHECK(!remove->isEnabled());
      CHECK(!patchy::ui::downloaded_ocr_models_present(folder));
      saw = true;
    }
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::show_preferences(window);
  CHECK(saw);
}

// Preferences with no model downloaded (GitHub issue 764). The Text Recognition group has its
// own status row with Download and Delete, so the engine picker above it shows no second
// Download button and its note leaves the size and the source to that row. The source in
// that row, and in the Object Selection and watermark model rows, is a link to the release
// page. The picker in the Recognize Text dialog has no other download control and keeps its
// button, its whole note and the size in its engine list; in Preferences the list reads plain
// "PP-OCR", so the size shows once, in the status row. Nothing here is pressed: every Download
// reaches the network.
void ui_preferences_text_recognition_offers_one_download() {
  if (!patchy::ai::ocr_models_supported()) {
    patchy::test::skip(patchy::test::SkipKind::platform, "this build cannot run the text recognition models");
  }
  QTemporaryDir scratch;
  CHECK(scratch.isValid());
  // Never created: no model of any kind is downloaded.
  const DownloadedModelsFolder pointed(QDir(scratch.path()).filePath(QStringLiteral("ai-models")));
  const SettingsGroupRestorer settings{QStringLiteral("ocr")};
  patchy::ui::MainWindow window;  // installs the download the picker's button runs
  show_window(window);
  const ScopedOcrEngines engines({model_engine_stand_in(false)});

  const auto links_to_release = [](const QLabel* label, const char* tag) {
    return label != nullptr && label->openExternalLinks() && label->textFormat() == Qt::RichText &&
           label->text().contains(
               QStringLiteral("href=\"https://github.com/SethRobinson/Patchy/releases/tag/%1\"").arg(QLatin1String(tag))) &&
           label->text().contains(QStringLiteral("github.com/SethRobinson/Patchy (release %1)</a>").arg(QLatin1String(tag))) &&
           !label->text().contains(QLatin1Char('@'));  // the link color is resolved, never a token
  };
  bool saw = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    try {
      CHECK(patchy::test::ui::select_preferences_page(*dialog, QStringLiteral("Tools")));
      auto* group = dialog->findChild<QWidget*>(QStringLiteral("preferencesOcrGroup"));
      auto* engine = dialog->findChild<QComboBox*>(QStringLiteral("preferencesOcrEngineCombo"));
      auto* note = dialog->findChild<QLabel*>(QStringLiteral("preferencesOcrUnavailableNote"));
      auto* picker_download = dialog->findChild<QPushButton*>(QStringLiteral("preferencesOcrDownloadButton"));
      auto* status = dialog->findChild<QLabel*>(QStringLiteral("preferencesOcrModelsStatus"));
      auto* download = dialog->findChild<QPushButton*>(QStringLiteral("preferencesDownloadOcrModelsButton"));
      CHECK(group != nullptr && engine != nullptr && note != nullptr && picker_download != nullptr &&
            status != nullptr && download != nullptr);
      if (group != nullptr && engine != nullptr && note != nullptr && picker_download != nullptr &&
          status != nullptr && download != nullptr) {
        saw = true;
        // The pictures first, so a failed check below still leaves them to look at.
        QApplication::processEvents();
        patchy::test::ui::capture_widget_artifact("ui_preferences_text_recognition_one_download", *group);
        patchy::test::ui::capture_widget_artifact("ui_preferences_tools_models_not_downloaded", *dialog);
        // The list names the engine without the size; the pick is still the same engine.
        CHECK(engine->currentText() == QStringLiteral("PP-OCR"));
        CHECK(engine->currentData().toString() == QStringLiteral("ppocr"));
        // The size shows once in the whole group, in the status row: not in a list row, not in
        // the note, not on a button.
        int sizes = 0;
        for (const auto* combo : group->findChildren<QComboBox*>()) {
          for (int row = 0; row < combo->count(); ++row) {
            sizes += static_cast<int>(combo->itemText(row).count(QStringLiteral("100 MB")));
          }
        }
        for (const auto* label : group->findChildren<QLabel*>()) {
          sizes += label->isVisibleTo(group) ? static_cast<int>(label->text().count(QStringLiteral("100 MB"))) : 0;
        }
        for (const auto* button : group->findChildren<QPushButton*>()) {
          sizes += button->isVisibleTo(group) ? static_cast<int>(button->text().count(QStringLiteral("100 MB"))) : 0;
        }
        CHECK(sizes == 1);
        CHECK(status->text().count(QStringLiteral("100 MB")) == 1);
        // One Download button in the group: the status row's.
        int shown = 0;
        for (const auto* button : group->findChildren<QPushButton*>()) {
          shown += button->text() == QStringLiteral("Download") && button->isVisibleTo(group) ? 1 : 0;
        }
        CHECK(shown == 1);
        CHECK(download->isVisibleTo(group) && download->isEnabled());
        CHECK(!picker_download->isVisibleTo(group));
        // The note still says what the engine reads and whose models they are, and no more.
        CHECK(note->isVisibleTo(group));
        CHECK(note->text().contains(QStringLiteral("PP-OCR reads Japanese")));
        CHECK(note->text().contains(QStringLiteral("Apache License 2.0")));
        CHECK(!note->text().contains(QStringLiteral("100 MB")));
        CHECK(!note->text().contains(QStringLiteral("github.com")));
        CHECK(!note->text().contains(QStringLiteral("ai-models-4")));
        // The size and the source are the status row's, the source as a link.
        CHECK(status->text().contains(QStringLiteral("not downloaded (100 MB from ")));
        CHECK(links_to_release(status, "ai-models-4"));
      }
      if (patchy::ai::segmentation_available()) {
        auto* model_status = dialog->findChild<QLabel*>(QStringLiteral("preferencesObjectSelectionModelStatus"));
        CHECK(model_status != nullptr && model_status->text().contains(QStringLiteral("not downloaded (234 MB from ")));
        CHECK(links_to_release(model_status, "ai-models-2"));
      }
      if (patchy::ai::trustmark_runtime_available()) {
        auto* watermark_status = dialog->findChild<QLabel*>(QStringLiteral("preferencesWatermarkModelsStatus"));
        CHECK(watermark_status != nullptr && watermark_status->text().contains(QStringLiteral("not downloaded (")));
        CHECK(links_to_release(watermark_status, "ai-models-3"));
      }
    } catch (const std::exception& error) {
      patchy::test::report_failure(error.what());  // never unwind through the dialog's event loop
    }
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::show_preferences(window);
  CHECK(saw);

  // Cancelled, so nothing was stored.
  CHECK(!patchy::ui::app_settings().contains(QStringLiteral("ocr/engine")));

  // Recognize Text: the size in the engine list, the picker's own Download button and the
  // whole note.
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("recognizeTextDialog"), [&saw_dialog](QDialog& dialog) {
    auto* engine = dialog.findChild<QComboBox*>(QStringLiteral("recognizeTextEngineCombo"));
    auto* note = dialog.findChild<QLabel*>(QStringLiteral("recognizeTextUnavailableNote"));
    auto* download = dialog.findChild<QPushButton*>(QStringLiteral("recognizeTextDownloadButton"));
    CHECK(engine != nullptr && note != nullptr && download != nullptr);
    if (engine != nullptr && note != nullptr && download != nullptr) {
      CHECK(engine->currentText() == QStringLiteral("PP-OCR (100 MB download)"));
      CHECK(download->isVisibleTo(&dialog));
      CHECK(note->text().contains(QStringLiteral("100 MB from github.com/SethRobinson/Patchy (release ai-models-4)")));
      CHECK(note->text().contains(QStringLiteral("Apache License 2.0")));
      saw_dialog = true;
    }
    dialog.reject();
  });
  CHECK(!patchy::ui::request_recognize_text(nullptr, {}).has_value());
  CHECK(saw_dialog);

  // The picker on its own: the option changes only what the row reads, and the row stays
  // right when the models arrive and when they are deleted again (the owner calls refresh()).
  QWidget host;
  patchy::ui::OcrEnginePicker picker(QStringLiteral("ownerRowTest"), &host);
  auto* list = host.findChild<QComboBox*>(QStringLiteral("ownerRowTestEngineCombo"));
  CHECK(list != nullptr);
  if (list != nullptr) {
    const auto install = [](bool downloaded) {
      patchy::ocr::set_engines_for_testing([engine = model_engine_stand_in(downloaded)] {
        return std::vector<std::shared_ptr<patchy::ocr::Engine>>{engine};
      });
    };
    int changes = 0;
    picker.on_changed([&changes] { ++changes; });
    CHECK(list->currentText() == QStringLiteral("PP-OCR (100 MB download)"));
    picker.set_owner_offers_download(true);
    CHECK(list->count() == 1 && list->currentIndex() == 0);
    CHECK(list->currentText() == QStringLiteral("PP-OCR"));
    CHECK(picker.engine_id() == QStringLiteral("ppocr"));
    CHECK(!picker.usable());
    CHECK(changes == 0);  // a new label is not a new pick
    install(true);
    picker.refresh();
    CHECK(list->currentText() == QStringLiteral("PP-OCR") && picker.usable());
    install(false);
    picker.refresh();
    CHECK(list->currentText() == QStringLiteral("PP-OCR") && !picker.usable());
    CHECK(picker.engine_id() == QStringLiteral("ppocr"));
    picker.set_owner_offers_download(false);
    CHECK(list->currentText() == QStringLiteral("PP-OCR (100 MB download)"));
    CHECK(picker.engine_id() == QStringLiteral("ppocr"));
  }
}

// GitHub issue 775. A dialog that shows the engine picker is only as large as its rows. While
// the models are missing the picker adds a wrapped note and a Download button under Language;
// once they arrive both go, and the dialog must give that room back instead of keeping a
// blank band under Language. Engine and Language are also rows of the dialog's own form, so
// their fields start where the fields under them start, and so do the note and the button
// (they sat under the labels in 1.48). On Wayland the compositor can bring the old size back
// right after the dialog shrinks: the dialog then takes its new size again.
struct PickerDialogCase {
  QString dialog_name;
  QString picker_prefix;
  // The field of the dialog's own row right under Language; empty when it has no rows.
  QString next_field;
  std::string shot;
  std::function<void()> open;
};

struct PickerDialogLook {
  bool measured{false};
  QSize size;
  int engine_x{-1};
  int language_x{-1};
  int next_x{-1};
  int engine_width{-1};
  int next_width{-1};
  // The note and the Download button while they show, else -1.
  int note_x{-1};
  int note_right{-1};
  int download_x{-1};
  // The note's height, and the height its text needs at the note's width.
  int note_height{-1};
  int note_needs{-1};
  // Blank pixels between two rows: Engine to Language, and Language to the dialog's own row.
  int gap_in_picker{-1};
  int gap_under_language{-1};
};

PickerDialogLook look_at_picker_dialog(QDialog& dialog, const PickerDialogCase& entry) {
  // Past the moment a list that follows its contents resizes itself (Qt's 20 ms timer) and
  // the layout pass that answers it.
  QTest::qWait(60);
  QApplication::processEvents();
  PickerDialogLook look;
  auto* engine = dialog.findChild<QComboBox*>(entry.picker_prefix + QStringLiteral("EngineCombo"));
  auto* language = dialog.findChild<QComboBox*>(entry.picker_prefix + QStringLiteral("LanguageCombo"));
  CHECK(engine != nullptr && language != nullptr);
  if (engine == nullptr || language == nullptr) {
    return look;
  }
  CHECK(engine->isVisibleTo(&dialog) && language->isVisibleTo(&dialog));
  const QRect engine_box(engine->mapTo(&dialog, QPoint(0, 0)), engine->size());
  const QRect language_box(language->mapTo(&dialog, QPoint(0, 0)), language->size());
  look.size = dialog.size();
  look.engine_x = engine_box.x();
  look.language_x = language_box.x();
  look.engine_width = engine_box.width();
  CHECK(language_box.width() == engine_box.width());
  look.gap_in_picker = language_box.top() - (engine_box.top() + engine_box.height());
  if (const auto* note = dialog.findChild<QLabel*>(entry.picker_prefix + QStringLiteral("UnavailableNote"));
      note != nullptr && note->isVisibleTo(&dialog)) {
    look.note_x = note->mapTo(&dialog, QPoint(0, 0)).x();
    look.note_right = look.note_x + note->width();
    look.note_height = note->height();
    look.note_needs = note->heightForWidth(note->width());
  }
  if (const auto* download = dialog.findChild<QPushButton*>(entry.picker_prefix + QStringLiteral("DownloadButton"));
      download != nullptr && download->isVisibleTo(&dialog)) {
    look.download_x = download->mapTo(&dialog, QPoint(0, 0)).x();
  }
  if (!entry.next_field.isEmpty()) {
    auto* next = dialog.findChild<QWidget*>(entry.next_field);
    CHECK(next != nullptr);
    if (next == nullptr) {
      return look;
    }
    CHECK(next->isVisibleTo(&dialog));
    const QRect next_box(next->mapTo(&dialog, QPoint(0, 0)), next->size());
    look.next_x = next_box.x();
    look.next_width = next_box.width();
    look.gap_under_language = next_box.top() - (language_box.top() + language_box.height());
  }
  look.measured = true;
  return look;
}

// `note_shown`: the note and Download sit between Language and the dialog's own row, so the
// spacing there is theirs to fill.
void check_picker_rows_line_up(const PickerDialogLook& look, const PickerDialogCase& entry, bool note_shown) {
  CHECK(look.measured);
  CHECK(look.engine_x == look.language_x);
  if (!entry.next_field.isEmpty()) {
    const bool even = note_shown || look.gap_under_language == look.gap_in_picker;
    if (look.engine_x != look.next_x || !even) {
      std::fprintf(stderr, "  %s: Engine field x %d, own row field x %d; gap Engine-Language %d, Language-own row %d\n",
                   entry.shot.c_str(), look.engine_x, look.next_x, look.gap_in_picker, look.gap_under_language);
    }
    // One label column for every row, fields of one width, and the same spacing between all
    // of them.
    CHECK(look.engine_x == look.next_x);
    CHECK(look.engine_width == look.next_width);
    CHECK(even);
    if (note_shown) {
      if (look.note_x != look.engine_x || look.download_x != look.engine_x) {
        std::fprintf(stderr, "  %s: Engine field x %d, note x %d (to %d), Download x %d, dialog %d wide\n",
                     entry.shot.c_str(), look.engine_x, look.note_x, look.note_right, look.download_x,
                     look.size.width());
      }
      // The note and its button are in the field column, under the two lists, and the note
      // wraps inside the dialog.
      CHECK(look.note_x == look.engine_x);
      CHECK(look.download_x == look.engine_x);
      CHECK(look.note_right <= look.size.width());
    }
  }
  if (note_shown) {
    // Every line of the note shows.
    CHECK(look.note_height >= look.note_needs);
  }
}

void ui_ocr_dialogs_fit_their_rows_after_the_download() {
  const SettingsGroupRestorer settings{QStringLiteral("ocr")};
  struct HookReset {
    ~HookReset() { patchy::ui::set_ocr_model_downloader({}); }
  } hook_reset;
  // The download: no network, the models are simply there afterwards.
  patchy::ui::set_ocr_model_downloader([](QWidget*) {
    patchy::ocr::set_engines_for_testing(
        [engine = model_engine_stand_in(true)] { return std::vector<std::shared_ptr<patchy::ocr::Engine>>{engine}; });
    return true;
  });

  patchy::ui::RecognizeTextDialogContext import_options;
  import_options.purpose = patchy::ui::RecognizeTextPurpose::PdfImport;
  patchy::ui::OcrChoiceRequest viewer;
  viewer.name = QStringLiteral("pdfViewerRecognize");
  viewer.title = QStringLiteral("Recognize Text");
  viewer.note = QStringLiteral("Reads the text on the pages that have none of their own (scanned pages), so Find "
                               "and text selection work on them. Nothing is saved to the PDF.");
  viewer.picker_prefix = QStringLiteral("pdfViewerOcr");
  viewer.accept_text = QStringLiteral("Recognize");
  const std::vector<PickerDialogCase> cases = {
      {QStringLiteral("pdfImportOcrOptionsDialog"), QStringLiteral("recognizeText"),
       QStringLiteral("recognizeTextResultCombo"), "ui_ocr_picker_dialog_import_options",
       [import_options] { (void)patchy::ui::request_recognize_text(nullptr, import_options); }},
      {QStringLiteral("recognizeTextDialog"), QStringLiteral("recognizeText"),
       QStringLiteral("recognizeTextSourceCombo"), "ui_ocr_picker_dialog_recognize_text",
       [] { (void)patchy::ui::request_recognize_text(nullptr, {}); }},
      {QStringLiteral("pdfViewerRecognizeDialog"), QStringLiteral("pdfViewerOcr"), QString(),
       "ui_ocr_picker_dialog_pdf_viewer", [viewer] { (void)patchy::ui::request_ocr_choice(nullptr, viewer); }},
  };
  for (const auto& entry : cases) {
    // Opened with the models already there: the size the dialog should end at.
    PickerDialogLook fresh;
    {
      const ScopedOcrEngines engines({model_engine_stand_in(true)});
      when_dialog_visible(entry.dialog_name, [&](QDialog& dialog) {
        fresh = look_at_picker_dialog(dialog, entry);
        patchy::test::ui::capture_widget_artifact(entry.shot + "_models_present", dialog);
        dialog.reject();
      });
      entry.open();
    }

    // Opened without them, then Download: the note and the button go, and so does their room.
    PickerDialogLook with_note;
    PickerDialogLook after;
    QSize after_stale_size;
    {
      const ScopedOcrEngines engines({model_engine_stand_in(false)});
      when_dialog_visible(entry.dialog_name, [&](QDialog& dialog) {
        auto* note = dialog.findChild<QLabel*>(entry.picker_prefix + QStringLiteral("UnavailableNote"));
        auto* download = dialog.findChild<QPushButton*>(entry.picker_prefix + QStringLiteral("DownloadButton"));
        CHECK(note != nullptr && download != nullptr);
        if (note == nullptr || download == nullptr) {
          dialog.reject();
          return;
        }
        with_note = look_at_picker_dialog(dialog, entry);
        CHECK(note->isVisibleTo(&dialog) && download->isVisibleTo(&dialog));
        patchy::test::ui::capture_widget_artifact(entry.shot + "_before_download", dialog);
        download->click();
        after = look_at_picker_dialog(dialog, entry);
        CHECK(!note->isVisibleTo(&dialog) && !download->isVisibleTo(&dialog));
        patchy::test::ui::capture_widget_artifact(entry.shot + "_after_download", dialog);
        // What a Wayland compositor does as the download's own window closes: its activation
        // configure, already on its way, carries the size the dialog had, and Qt takes it.
        dialog.resize(with_note.size);
        QTest::qWait(50);
        after_stale_size = dialog.size();
        dialog.reject();
      });
      entry.open();
    }

    // A dialog the user made larger keeps what they added.
    const QSize added(48, 36);
    PickerDialogLook enlarged;
    {
      const ScopedOcrEngines engines({model_engine_stand_in(false)});
      when_dialog_visible(entry.dialog_name, [&](QDialog& dialog) {
        auto* download = dialog.findChild<QPushButton*>(entry.picker_prefix + QStringLiteral("DownloadButton"));
        CHECK(download != nullptr);
        if (download == nullptr) {
          dialog.reject();
          return;
        }
        QApplication::processEvents();
        dialog.resize(dialog.size() + added);
        QApplication::processEvents();
        download->click();
        enlarged = look_at_picker_dialog(dialog, entry);
        dialog.reject();
      });
      entry.open();
    }

    // Another engine picked while the dialog is open: the note comes and goes, and the dialog
    // is each time the size it opens at in that state.
    PickerDialogLook picked_missing;
    QSize before_pick;
    QSize after_pick_back;
    {
      FakeEngineConfig built_in;
      built_in.id = "windows";
      built_in.languages = {{"en-US", "English"}};
      const ScopedOcrEngines engines({patchy::ocr::make_fake_engine(built_in), model_engine_stand_in(false)});
      when_dialog_visible(entry.dialog_name, [&](QDialog& dialog) {
        auto* engine = dialog.findChild<QComboBox*>(entry.picker_prefix + QStringLiteral("EngineCombo"));
        auto* note = dialog.findChild<QLabel*>(entry.picker_prefix + QStringLiteral("UnavailableNote"));
        CHECK(engine != nullptr && note != nullptr);
        if (engine == nullptr || note == nullptr) {
          dialog.reject();
          return;
        }
        before_pick = look_at_picker_dialog(dialog, entry).size;
        CHECK(engine->currentData().toString() == QStringLiteral("windows"));
        CHECK(!note->isVisibleTo(&dialog));
        engine->setCurrentIndex(engine->findData(QStringLiteral("ppocr")));
        picked_missing = look_at_picker_dialog(dialog, entry);
        CHECK(note->isVisibleTo(&dialog));
        engine->setCurrentIndex(engine->findData(QStringLiteral("windows")));
        after_pick_back = look_at_picker_dialog(dialog, entry).size;
        CHECK(!note->isVisibleTo(&dialog));
        dialog.reject();
      });
      entry.open();
    }

    // The checks last, so a failed one still leaves every picture above to look at.
    CHECK(fresh.measured && with_note.measured && after.measured && enlarged.measured);
    if (after.size != fresh.size || enlarged.size != fresh.size + added || after_stale_size != fresh.size) {
      std::fprintf(stderr,
                   "  %s: %dx%d with the note, %dx%d after the download, %dx%d opened with the models; enlarged by "
                   "%dx%d it ended %dx%d; after the old size came back %dx%d\n",
                   entry.shot.c_str(), with_note.size.width(), with_note.size.height(), after.size.width(),
                   after.size.height(), fresh.size.width(), fresh.size.height(), added.width(), added.height(),
                   enlarged.size.width(), enlarged.size.height(), after_stale_size.width(), after_stale_size.height());
    }
    CHECK(with_note.size.height() > fresh.size.height());
    CHECK(after.size == fresh.size);
    CHECK(enlarged.size == fresh.size + added);
    CHECK(after_stale_size == fresh.size);
    if (picked_missing.size != with_note.size || after_pick_back != before_pick) {
      std::fprintf(stderr, "  %s: %dx%d before the pick, %dx%d with PP-OCR picked (%dx%d opened with the note), %dx%d back\n",
                   entry.shot.c_str(), before_pick.width(), before_pick.height(), picked_missing.size.width(),
                   picked_missing.size.height(), with_note.size.width(), with_note.size.height(),
                   after_pick_back.width(), after_pick_back.height());
    }
    CHECK(picked_missing.size == with_note.size);
    CHECK(after_pick_back == before_pick);
    check_picker_rows_line_up(picked_missing, entry, true);
    check_picker_rows_line_up(fresh, entry, false);
    check_picker_rows_line_up(with_note, entry, true);
    check_picker_rows_line_up(after, entry, false);
  }
}

// resize_window_and_hold (GitHub issue 775; docs/wayland.md, "A resize that the compositor
// undoes"). A Wayland compositor's configure can put a window back to the size it had just
// before code resized it. For a short time after the resize, that exact size is answered by
// resizing again; every other size, and the same size later, is left alone.
void ui_held_window_resize_answers_a_stale_size() {
  const QSize large(400, 300);
  const QSize small(400, 200);
  const QSize other(420, 260);
  QWidget window;
  window.resize(large);
  window.show();
  QApplication::processEvents();
  CHECK(window.size() == large);

  patchy::ui::resize_window_and_hold(window, small);
  CHECK(window.size() == small);
  // The old size comes back, as often as the hold answers it.
  for (int round = 0; round < patchy::ui::kHeldWindowSizeAttempts; ++round) {
    window.resize(large);
    CHECK(window.size() == large);
    QTest::qWait(30);
    CHECK(window.size() == small);
  }
  // Asked for once more, it stays: nothing fights a size someone keeps setting.
  window.resize(large);
  QTest::qWait(30);
  CHECK(window.size() == large);

  // Any other size is the user's at once.
  patchy::ui::resize_window_and_hold(window, small);
  window.resize(other);
  QTest::qWait(30);
  CHECK(window.size() == other);

  // A new call replaces the earlier hold, which would otherwise take this resize back.
  patchy::ui::resize_window_and_hold(window, small);
  patchy::ui::resize_window_and_hold(window, other);
  QTest::qWait(30);
  CHECK(window.size() == other);

  // Past the hold time the old size is the user's too.
  patchy::ui::resize_window_and_hold(window, small);
  QTest::qWait(patchy::ui::kHeldWindowSizeMs + 150);
  window.resize(other);
  QTest::qWait(30);
  CHECK(window.size() == other);

  // A window that is not showing is only resized.
  window.hide();
  patchy::ui::resize_window_and_hold(window, small);
  CHECK(window.size() == small);
  CHECK(window.findChildren<QObject*>(QStringLiteral("patchyHeldWindowSize")).isEmpty());
}

// PATCHY_DOWNLOADED_MODELS_DIR (docs/visual-qa.md) moves the downloaded models folder for a
// run: where the models are looked for, downloaded to and deleted from. A package check
// points it at staged models, so it never reads or writes the user's own folder. The
// folder here has a Unicode name (the variable is a path).
void ui_downloaded_models_folder_follows_the_environment() {
  struct Restore {
    QByteArray previous{qgetenv("PATCHY_DOWNLOADED_MODELS_DIR")};
    bool had{qEnvironmentVariableIsSet("PATCHY_DOWNLOADED_MODELS_DIR")};
    std::filesystem::path engine_folder{patchy::ai::downloaded_model_directory()};
    ~Restore() {
      if (had) {
        qputenv("PATCHY_DOWNLOADED_MODELS_DIR", previous);
      } else {
        qunsetenv("PATCHY_DOWNLOADED_MODELS_DIR");
      }
      patchy::ai::release_ocr_models();
      patchy::ai::set_downloaded_model_directory(engine_folder);
    }
  } restore;
  const auto root = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(patchy::test::kUnicodeCombinedStem)));
  const auto folder = QDir(root).filePath(QStringLiteral("redirected-models"));
  // qputenv takes local 8-bit bytes, the ANSI code page on Windows; the wide call keeps
  // every character.
#ifdef Q_OS_WIN
  CHECK(_wputenv_s(L"PATCHY_DOWNLOADED_MODELS_DIR", folder.toStdWString().c_str()) == 0);
#else
  qputenv("PATCHY_DOWNLOADED_MODELS_DIR", folder.toUtf8());
#endif
  // With no folder configured yet, the redirected one is the answer, and configuring
  // hands it to the engines.
  patchy::ai::set_downloaded_model_directory({});
  CHECK(QDir(patchy::ui::downloaded_models_folder()) == QDir(folder));
  patchy::ui::configure_downloaded_object_selection_model();
  CHECK(QDir(patchy::ui::to_qstring(patchy::ai::downloaded_model_directory())) == QDir(folder));
  CHECK(!patchy::ui::downloaded_ocr_models_present(patchy::ui::downloaded_models_folder()));
  write_stand_ins(folder);
  CHECK(patchy::ui::downloaded_ocr_models_present(patchy::ui::downloaded_models_folder()));
  QString error;
  CHECK(patchy::ui::delete_downloaded_ocr_models(patchy::ui::downloaded_models_folder(), &error));
  CHECK(!QDir(folder).exists());
}

// --- on request only: the real download ------------------------------------------------

// The two tests below reach the network, so they run only when PATCHY_TEST_OCR_DOWNLOAD=1
// (remote-build.ps1 -TestEnv 'PATCHY_TEST_OCR_DOWNLOAD=1'). Everything else in the suite
// stays offline.
void skip_unless_network_download_enabled() {
  if (qEnvironmentVariableIntValue("PATCHY_TEST_OCR_DOWNLOAD") == 0) {
    patchy::test::skip(patchy::test::SkipKind::other,
                       "opt-in: PATCHY_TEST_OCR_DOWNLOAD=1 downloads the text recognition models from the network");
  }
  if (!patchy::ai::ocr_models_supported()) {
    patchy::test::skip(patchy::test::SkipKind::platform, "this build cannot run the text recognition models");
  }
}

QByteArray sha256_hex_of(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return hash.addData(&file) ? hash.result().toHex() : QByteArray();
}

// Every file in `folder` is one of the pinned files, whole: nothing partial, nothing else.
void check_only_whole_pinned_files(const QString& folder) {
  const auto& files = patchy::ui::ocr_model_download_files();
  const auto names = QDir(folder).entryList(QDir::Files | QDir::Hidden | QDir::System);
  for (const auto& name : names) {
    const auto pinned = std::find_if(files.begin(), files.end(), [&](const auto& file) { return file.name == name; });
    if (pinned == files.end()) {
      std::fprintf(stderr, "  unexpected file left in the models folder: %s\n", name.toUtf8().constData());
    }
    CHECK(pinned != files.end());
    if (pinned != files.end()) {
      CHECK(QFileInfo(QDir(folder).filePath(name)).size() == pinned->size);
      CHECK(sha256_hex_of(QDir(folder).filePath(name)) == pinned->sha256_hex);
    }
  }
}

QString squeezed_lower(const QString& text) {
  QString out;
  for (const auto ch : text) {
    if (!ch.isSpace()) {
      out.append(ch.toLower());
    }
  }
  return out;
}

// What the download's progress dialog showed, sampled while the Download button's own
// event loop runs.
struct DownloadWatch {
  int sightings{0};
  int highest_bar{0};
  QString heading;
  QString file;
  bool cancel_when_started{false};
  bool cancel_clicked{false};
};

// Presses `download` and returns when the download it starts has ended, one way or the
// other; the milliseconds it took.
qint64 press_download_and_watch(QPushButton& download, DownloadWatch& watch) {
  QTimer poll;
  poll.setInterval(15);
  QObject::connect(&poll, &QTimer::timeout, &download, guarded([&watch] {
    auto* progress = find_top_level_dialog(QStringLiteral("ocrModelDownloadDialog"));
    if (progress == nullptr) {
      return;
    }
    ++watch.sightings;
    auto* bar = progress->findChild<QProgressBar*>(QStringLiteral("modelDownloadProgressBar"));
    auto* heading = progress->findChild<QLabel*>(QStringLiteral("modelDownloadHeadingLabel"));
    auto* file = progress->findChild<QLabel*>(QStringLiteral("modelDownloadFileLabel"));
    auto* cancel = progress->findChild<QPushButton*>(QStringLiteral("modelDownloadCancelButton"));
    if (bar == nullptr || heading == nullptr || file == nullptr || cancel == nullptr) {
      return;
    }
    watch.highest_bar = std::max(watch.highest_bar, bar->value());
    watch.heading = heading->text();
    watch.file = file->text();
    if (watch.cancel_when_started && !watch.cancel_clicked && bar->value() > 0) {
      watch.cancel_clicked = true;
      cancel->click();
    }
  }));
  poll.start();
  QElapsedTimer timer;
  timer.start();
  download.click();
  poll.stop();
  return timer.elapsed();
}

// The whole feature against the real links: Preferences says the models are missing, its
// Download button fetches them (cancelled once part way, which must leave nothing partial,
// then to the end), every file is the pinned one, the engine reads drawn text from the
// files that arrived, and Delete takes them away again. The models folder has a Unicode
// name, as a user profile named in Japanese gives it: the files are written there and the
// engine loads its networks and character lists from there.
void ui_ocr_models_download_from_the_network_if_enabled() {
  skip_unless_network_download_enabled();
  const auto root = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(patchy::test::kUnicodeCombinedStem)));
  const auto folder = QDir(root).filePath(QStringLiteral("network-models"));
  const DownloadedModelsFolder pointed(folder);
  patchy::ui::MainWindow window;
  show_window(window);
  // The engines this machine really has, the downloadable one among them.
  const patchy::test::ui::ScopedRealOcrEngines real_engines;
  const auto engine = patchy::ai::ocr_model_engine();
  CHECK(engine != nullptr);
  if (engine == nullptr) {
    return;
  }
  CHECK(engine->unavailable() == patchy::ocr::Unavailable::NotDownloaded);

  bool saw = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* status = dialog->findChild<QLabel*>(QStringLiteral("preferencesOcrModelsStatus"));
    auto* download = dialog->findChild<QPushButton*>(QStringLiteral("preferencesDownloadOcrModelsButton"));
    auto* remove = dialog->findChild<QPushButton*>(QStringLiteral("preferencesDeleteOcrModelsButton"));
    auto* engines = dialog->findChild<QComboBox*>(QStringLiteral("preferencesOcrEngineCombo"));
    CHECK(status != nullptr && download != nullptr && remove != nullptr && engines != nullptr);
    if (status == nullptr || download == nullptr || remove == nullptr || engines == nullptr) {
      dialog->reject();
      return;
    }
    CHECK(status->text().contains(QStringLiteral("not downloaded")));
    CHECK(download->isEnabled());
    CHECK(!remove->isEnabled());
    const auto row_text = [engines] {
      const int row = engines->findData(QStringLiteral("ppocr"));
      return row < 0 ? QString() : engines->itemText(row);
    };
    CHECK(row_text() == QStringLiteral("PP-OCR"));  // Preferences: the size is the status row's

    // Cancelled once bytes are arriving: the models are still missing and nothing partial
    // stays (files that had already arrived whole may).
    DownloadWatch cancelled;
    cancelled.cancel_when_started = true;
    press_download_and_watch(*download, cancelled);
    CHECK(cancelled.cancel_clicked);
    CHECK(find_top_level_dialog(QStringLiteral("ocrModelDownloadDialog")) == nullptr);
    CHECK(status->text().contains(QStringLiteral("not downloaded")));
    CHECK(download->isEnabled());
    CHECK(!patchy::ui::downloaded_ocr_models_present(folder));
    check_only_whole_pinned_files(folder);
    CHECK(engine->unavailable() == patchy::ocr::Unavailable::NotDownloaded);

    // To the end.
    DownloadWatch whole;
    const auto elapsed = press_download_and_watch(*download, whole);
    std::fprintf(stderr, "  text recognition models: %d MB downloaded in %.1f s (dialog seen %d times, last: %s)\n",
                 patchy::ui::ocr_model_download_megabytes(), static_cast<double>(elapsed) / 1000.0, whole.sightings,
                 whole.file.toUtf8().constData());
    if (!status->text().contains(QStringLiteral("downloaded (100 MB)"))) {
      std::fprintf(stderr, "  status after the download: %s | status bar: %s\n", status->text().toUtf8().constData(),
                   window.statusBar()->currentMessage().toUtf8().constData());
    }
    CHECK(whole.sightings > 0);
    CHECK(whole.highest_bar > 0);
    CHECK(whole.heading.contains(QStringLiteral("of 100 MB")));
    CHECK(whole.file.contains(QStringLiteral("of 20")));
    CHECK(find_top_level_dialog(QStringLiteral("ocrModelDownloadDialog")) == nullptr);
    CHECK(status->text().contains(QStringLiteral("downloaded (100 MB)")));
    CHECK(!download->isEnabled());
    CHECK(remove->isEnabled());
    CHECK(row_text() == QStringLiteral("PP-OCR"));
    CHECK(patchy::ui::downloaded_ocr_models_present(folder));

    // All twenty, each the pinned bytes, and nothing else in the folder.
    for (const auto& file : patchy::ui::ocr_model_download_files()) {
      const auto path = QDir(folder).filePath(file.name);
      CHECK(QFileInfo(path).size() == file.size);
      CHECK(sha256_hex_of(path) == file.sha256_hex);
    }
    check_only_whole_pinned_files(folder);
    CHECK(QDir(folder).entryList(QDir::Files).size() == 20);

    // The engine runs from the files that arrived: drawn text comes back.
    CHECK(engine->unavailable() == patchy::ocr::Unavailable::None);
    if (engine->unavailable() == patchy::ocr::Unavailable::None) {
      patchy::test::ui::OcrTestPage page(900, 260);
      const auto font = patchy::test::ui::ocr_test_font(40);
      const QString first = QStringLiteral("Downloaded models read");
      const QString second = QStringLiteral("this line of text 12345");
      page.draw(first, 40, 40, font);
      page.draw(second, 40, 130, font);
      const patchy::ocr::ImageView view{page.image.constBits(), page.image.width(), page.image.height(),
                                        page.image.bytesPerLine(), patchy::ocr::PixelLayout::Rgba8};
      const auto result = engine->open("en")->recognize(view);
      const auto text = result.text();
      const auto read = QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
      if (squeezed_lower(read) != squeezed_lower(first + second)) {
        std::fprintf(stderr, "  the engine read: %s\n", read.toUtf8().constData());
      }
      CHECK(result.lines.size() == 2);
      CHECK(squeezed_lower(read) == squeezed_lower(first + second));
    }

    // Delete: exactly those files go, and the engine is a download again.
    remove->click();
    CHECK(status->text().contains(QStringLiteral("not downloaded")));
    CHECK(download->isEnabled());
    CHECK(!remove->isEnabled());
    CHECK(row_text() == QStringLiteral("PP-OCR"));  // Preferences: the size is the status row's
    CHECK(!QDir(folder).exists());
    CHECK(engine->unavailable() == patchy::ocr::Unavailable::NotDownloaded);
    saw = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::show_preferences(window);
  CHECK(saw);
}

// The fallback links through the app's own downloader: a first link that cannot serve the
// file (GitHub answers 404) must end at the publisher's pinned copy, with the same bytes.
// One file from each fallback host, and one more from the first.
void ui_ocr_model_fallback_links_serve_the_pinned_files_if_enabled() {
  skip_unless_network_download_enabled();
  QTemporaryDir scratch;
  CHECK(scratch.isValid());
  const auto folder = QDir(scratch.path()).filePath(QStringLiteral("ai-models"));
  std::vector<patchy::ui::DownloadableModelFile> list;
  for (const auto& file : patchy::ui::ocr_model_download_files()) {
    if (file.name == QStringLiteral("ppocr_v6_small_rec.yml") || file.name == QStringLiteral("ppocr_el_rec.yml") ||
        file.name == QStringLiteral("ppocr_LICENSE.txt")) {
      auto broken = file;
      broken.url = QUrl(file.url.toString() + QStringLiteral(".missing"));
      list.push_back(std::move(broken));
    }
  }
  CHECK(list.size() == 3);
  QObject owner;
  std::vector<QUrl> links;
  patchy::ui::ModelDownloadResult result;
  bool done = false;
  QEventLoop loop;
  const auto job = patchy::ui::start_model_download(
      &owner, folder, list,
      [&links](const patchy::ui::ModelDownloadProgress& progress) {
        if (links.empty() || links.back() != progress.url) {
          links.push_back(progress.url);
        }
      },
      [&](patchy::ui::ModelDownloadResult finished) {
        result = std::move(finished);
        done = true;
        loop.quit();
      });
  if (!done) {
    QTimer::singleShot(240000, &loop, &QEventLoop::quit);
    loop.exec();
  }
  CHECK(done);
  if (!result.ok) {
    std::fprintf(stderr, "  fallback download failed: %s\n", result.error.toUtf8().constData());
    for (const auto& link : links) {
      std::fprintf(stderr, "    tried %s\n", link.toString().toUtf8().constData());
    }
  }
  CHECK(result.ok);
  for (const auto& file : list) {
    const auto path = QDir(folder).filePath(file.name);
    CHECK(QFileInfo(path).size() == file.size);
    CHECK(sha256_hex_of(path) == file.sha256_hex);
    // The broken first link was tried, then the fallback.
    CHECK(std::find(links.begin(), links.end(), file.url) != links.end());
    CHECK(std::find(links.begin(), links.end(), file.fallback_urls.front()) != links.end());
  }
  check_only_whole_pinned_files(folder);
}

}  // namespace

std::vector<patchy::test::TestCase> ocr_download_ui_tests() {
  return {
      {"ui_ocr_model_download_list_is_pinned", ui_ocr_model_download_list_is_pinned},
      {"ui_ocr_models_delete_removes_only_their_files", ui_ocr_models_delete_removes_only_their_files},
      {"ui_ocr_picker_offers_the_model_download", ui_ocr_picker_offers_the_model_download},
      {"ui_ocr_dialogs_fit_their_rows_after_the_download", ui_ocr_dialogs_fit_their_rows_after_the_download},
      {"ui_held_window_resize_answers_a_stale_size", ui_held_window_resize_answers_a_stale_size},
      {"ui_preferences_text_recognition_models_status_and_delete",
       ui_preferences_text_recognition_models_status_and_delete},
      {"ui_preferences_text_recognition_offers_one_download", ui_preferences_text_recognition_offers_one_download},
      {"ui_downloaded_models_folder_follows_the_environment", ui_downloaded_models_folder_follows_the_environment},
      {"ui_ocr_models_download_from_the_network_if_enabled", ui_ocr_models_download_from_the_network_if_enabled},
      {"ui_ocr_model_fallback_links_serve_the_pinned_files_if_enabled",
       ui_ocr_model_fallback_links_serve_the_pinned_files_if_enabled},
  };
}
