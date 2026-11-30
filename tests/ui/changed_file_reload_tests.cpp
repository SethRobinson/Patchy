// Opening a file again after its disk copy changed (docs/document-tabs.md, "A file that
// changed on disk"): the open document comes forward and Patchy asks Reload or Keep. Keep is
// the default and Esc's answer and changes nothing; Reload is Revert's reload, asked once. An
// unchanged file, Patchy's own saves, a file that is gone, and scripted or unattended runs
// never ask.
#include "core/document.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/recent_thumbnails.hpp"
#include "ui/script_engine.hpp"
#include "ui/start_panel.hpp"
#include "ui/theme_manager.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

const QColor kOldColor(200, 40, 40);
const QColor kNewColor(40, 90, 220);

void write_image(const QString& path, QColor color, QSize size = QSize(24, 16)) {
  QImage image(size, QImage::Format_RGBA8888);
  image.fill(color);
  CHECK(image.save(path));
}

QDateTime modified_time(const QString& path) {
  return QFileInfo(path).lastModified();
}

void set_modified_time(const QString& path, const QDateTime& time) {
  QFile file(path);
  CHECK(file.open(QIODevice::ReadWrite));
  CHECK(file.setFileTime(time, QFileDevice::FileModificationTime));
}

// Another program saving the file: new pixels, and a modified time that is always later than
// the one before, so no test depends on how fast the disk's clock ticks.
void change_on_disk(const QString& path, QColor color, QSize size = QSize(24, 16)) {
  const auto later = modified_time(path).addSecs(5);
  write_image(path, color, size);
  set_modified_time(path, later);
}

QColor document_color(MainWindow& window) {
  const auto& layers = std::as_const(MainWindowTestAccess::document(window)).layers();
  if (layers.empty()) {
    return {};
  }
  const auto* px = layers.front().pixels().pixel(1, 1);
  return QColor(px[0], px[1], px[2]);
}

std::size_t layer_count(MainWindow& window) {
  return std::as_const(MainWindowTestAccess::document(window)).layers().size();
}

QTabWidget* document_tabs(MainWindow& window) {
  return window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
}

bool active_file_is(MainWindow& window, const QString& path) {
  return QFileInfo(MainWindowTestAccess::active_session_path(window)) == QFileInfo(path);
}

enum class Answer { Reload, Keep, Escape, CloseBox, Enter };

struct Prompt {
  QString text;
  QString detail;
  QStringList buttons;
  QString default_button;
  QString escape_button;
  QString active_path;  // the document that was active while the prompt showed
};

QString plain_label(const QAbstractButton* button) {
  return button != nullptr ? button->text().remove(QLatin1Char('&')) : QString();
}

struct Outcome {
  std::vector<Prompt> prompts;
  bool open_failed_box{false};
};

// Runs `open` and then the event loop, answering each prompt with the next of `answers`
// (Keep past the end) until all of them were used and nothing more asks. Without answers
// nothing may ask: the caller checks that `prompts` is empty. `inspect` sees each box before
// it is answered.
Outcome run_open(MainWindow& window, const std::function<void()>& open, const std::vector<Answer>& answers = {},
                 const std::function<void(QMessageBox&)>& inspect = {}) {
  Outcome outcome;
  // Each box is answered once: on macOS Qt animates Esc's click, so the box stays up for
  // a few timer ticks after it. A new box clears the pointer even at the same address.
  QPointer<QMessageBox> answered;
  QTimer driver;
  driver.setInterval(10);
  QObject::connect(&driver, &QTimer::timeout, guarded([&] {
    if (auto* failed = find_top_level_dialog(QStringLiteral("openFailedMessageBox"));
        failed != nullptr && failed->isVisible()) {
      outcome.open_failed_box = true;
      failed->reject();
      return;
    }
    auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("changedFileMessageBox")));
    if (box == nullptr || !box->isVisible() || box == answered) {
      return;
    }
    answered = box;
    Prompt prompt;
    prompt.text = box->text();
    prompt.detail = box->informativeText();
    QAbstractButton* reload = nullptr;
    QAbstractButton* keep = nullptr;
    for (auto* button : box->buttons()) {
      const auto label = plain_label(button);
      prompt.buttons << label;
      reload = label == QStringLiteral("Reload") ? button : reload;
      keep = label == QStringLiteral("Keep") ? button : keep;
    }
    prompt.default_button = plain_label(box->defaultButton());
    prompt.escape_button = plain_label(box->escapeButton());
    prompt.active_path = MainWindowTestAccess::active_session_path(window);
    const auto answer = outcome.prompts.size() < answers.size() ? answers[outcome.prompts.size()] : Answer::Keep;
    outcome.prompts.push_back(prompt);
    if (inspect) {
      inspect(*box);
    }
    if (reload == nullptr || keep == nullptr) {
      box->reject();
      return;
    }
    switch (answer) {
      case Answer::Reload:
        reload->click();
        break;
      case Answer::Keep:
        keep->click();
        break;
      case Answer::Escape:
        QTest::keyClick(box, Qt::Key_Escape);
        break;
      case Answer::CloseBox:
        box->close();
        break;
      case Answer::Enter:
        QTest::keyClick(box, Qt::Key_Return);
        break;
    }
  }));
  driver.start();
  open();
  if (!answers.empty()) {
    (void)process_events_until([&] { return outcome.prompts.size() >= answers.size(); });
  }
  process_events_for(120);  // anything else that would ask has asked by now
  return outcome;
}

Outcome open_again(MainWindow& window, const QString& path, const std::vector<Answer>& answers = {},
                   const std::function<void(QMessageBox&)>& inspect = {}) {
  return run_open(
      window, [&] { MainWindowTestAccess::open_document_path_as_user(window, path); }, answers, inspect);
}

// Runs the document tab menu's `object_name` for `tab_index`.
bool trigger_tab_menu_action(MainWindow& window, int tab_index, const QString& object_name) {
  auto* tabs = document_tabs(window);
  auto* bar = tabs != nullptr ? tabs->tabBar() : nullptr;
  if (bar == nullptr) {
    return false;
  }
  bool triggered = false;
  QTimer::singleShot(0, [&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("documentTabContextMenu")) {
        continue;
      }
      for (auto* action : menu->actions()) {
        if (action->objectName() == object_name && action->isEnabled()) {
          triggered = true;
          action->trigger();
          break;
        }
      }
      menu->close();
      return;
    }
  });
  const auto point = bar->tabRect(tab_index).center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, point, bar->mapToGlobal(point));
  QApplication::sendEvent(bar, &event);
  QApplication::processEvents();
  return triggered;
}

struct RecentRestorers {
  SettingsValueRestorer open_directory{QStringLiteral("lastOpenDirectory")};
  SettingsValueRestorer save_directory{QStringLiteral("lastSaveDirectory")};
  SettingsValueRestorer files{QStringLiteral("recentFiles")};
  SettingsValueRestorer folders{QStringLiteral("recentFolders")};
};

// Without unsaved changes: Keep leaves the document alone and the next open asks again,
// Reload shows the new version in the same tab place, and then nothing is left to ask.
void ui_changed_file_asks_reload_or_keep() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  auto* tabs = document_tabs(window);
  CHECK(tabs != nullptr);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* file_canvas = MainWindowTestAccess::canvas(window);
  const auto file_index = tabs->indexOf(file_canvas);
  const auto undo_depth = MainWindowTestAccess::active_session_undo_depth(window);
  // Another document after it: the file's tab must come forward before the question, and the
  // reloaded tab must come back to its own place.
  MainWindowTestAccess::create_default_document(window);
  QApplication::processEvents();
  auto* other_canvas = MainWindowTestAccess::canvas(window);
  const auto sessions = MainWindowTestAccess::session_count(window);
  CHECK(file_index == 1 && tabs->count() == 3);

  // Unchanged: the tab switch alone.
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == file_canvas);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("poster.png is already open")));

  change_on_disk(path, kNewColor);
  tabs->setCurrentWidget(other_canvas);
  QApplication::processEvents();
  const auto kept = open_again(window, path, {Answer::Keep}).prompts;
  CHECK(kept.size() == 1);
  if (kept.size() != 1) {
    return;
  }
  CHECK(kept[0].text.contains(QStringLiteral("poster.png")));
  CHECK(!kept[0].detail.contains(QStringLiteral("unsaved")));
  CHECK(kept[0].buttons.size() == 2);
  CHECK(kept[0].default_button == QStringLiteral("Keep"));
  CHECK(kept[0].escape_button == QStringLiteral("Keep"));
  CHECK(kept[0].active_path.endsWith(QStringLiteral("poster.png")));
  CHECK(MainWindowTestAccess::canvas(window) == file_canvas);
  CHECK(document_color(window) == kOldColor);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == undo_depth);
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  CHECK(active_file_is(window, path));

  // The file still differs from the document, so the next open asks again (Enter is Keep),
  // and so does the open after a newer change.
  CHECK(open_again(window, path, {Answer::Enter}).prompts.size() == 1);
  CHECK(document_color(window) == kOldColor);
  const QColor newest(30, 160, 60);
  change_on_disk(path, newest);
  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  auto* reloaded = MainWindowTestAccess::canvas(window);
  CHECK(reloaded != file_canvas);
  CHECK(document_color(window) == newest);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  CHECK(tabs->count() == 3 && tabs->indexOf(reloaded) == file_index);
  CHECK(active_file_is(window, path));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Reloaded poster.png")));

  // The reloaded document matches the file.
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == reloaded);

  // Another size is a change even with the modified time put back, and an older time (a
  // restored backup) is a change too.
  const auto time = modified_time(path);
  write_image(path, kOldColor, QSize(160, 150));
  set_modified_time(path, time);
  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  CHECK(document_color(window) == kOldColor);
  set_modified_time(path, time.addSecs(-3600));
  CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);
}

// With unsaved changes the prompt says so; only Reload gives them up, and Revert's own
// question never follows it.
void ui_changed_file_with_unsaved_changes_warns_and_keeps() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* file_canvas = MainWindowTestAccess::canvas(window);
  const auto saved_layers = layer_count(window);
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  const auto edited_undo_depth = MainWindowTestAccess::active_session_undo_depth(window);
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  change_on_disk(path, kNewColor);

  for (const auto answer : {Answer::Escape, Answer::CloseBox, Answer::Enter, Answer::Keep}) {
    const auto prompts = open_again(window, path, {answer}).prompts;
    CHECK(prompts.size() == 1);
    if (prompts.size() != 1) {
      return;
    }
    CHECK(prompts[0].detail.contains(QStringLiteral("unsaved changes")));
    CHECK(prompts[0].detail.contains(QStringLiteral("lost")));
    CHECK(prompts[0].default_button == QStringLiteral("Keep"));
    CHECK(prompts[0].escape_button == QStringLiteral("Keep"));
    CHECK(MainWindowTestAccess::canvas(window) == file_canvas);
    CHECK(layer_count(window) == saved_layers + 1);
    CHECK(MainWindowTestAccess::active_session_is_modified(window));
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == edited_undo_depth);
    CHECK(active_file_is(window, path));
  }

  bool revert_asked = false;
  QTimer watch;
  watch.setInterval(5);
  QObject::connect(&watch, &QTimer::timeout, [&] {
    if (auto* box = find_top_level_dialog(QStringLiteral("revertDocumentMessageBox")); box != nullptr) {
      revert_asked = true;
      box->reject();
    }
  });
  watch.start();
  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  CHECK(!revert_asked);
  CHECK(MainWindowTestAccess::canvas(window) != file_canvas);
  CHECK(document_color(window) == kNewColor);
  CHECK(layer_count(window) == saved_layers);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
}

// Save, Save As, Rename File, Reopen Document and Revert leave the document matching its
// file. Another program's change is still seen after each, and through a rename.
void ui_changed_file_own_saves_and_renames_never_ask() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  const auto copy_path = temp.filePath(QStringLiteral("poster copy.psd"));
  const auto renamed_path = temp.filePath(QStringLiteral("final.psd"));
  write_image(path, kOldColor);
  // An old file, so a save is sure to move its time.
  set_modified_time(path, modified_time(path).addSecs(-3600));
  MainWindow window;
  show_window(window);
  auto* tabs = document_tabs(window);
  CHECK(tabs != nullptr);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);

  // Save.
  const auto opened_time = modified_time(path);
  CHECK(MainWindowTestAccess::save_document(window));
  CHECK(modified_time(path) != opened_time);
  CHECK(open_again(window, path).prompts.empty());

  // A save over another program's change replaces that change, so nothing is left to ask.
  change_on_disk(path, kNewColor);
  CHECK(MainWindowTestAccess::save_document(window));
  CHECK(open_again(window, path).prompts.empty());

  // An export to another file says nothing about this one.
  CHECK(MainWindowTestAccess::export_document_to_path(window, temp.filePath(QStringLiteral("export.png")), {}));
  CHECK(open_again(window, path).prompts.empty());
  change_on_disk(path, kNewColor);
  CHECK(MainWindowTestAccess::export_document_to_path(window, temp.filePath(QStringLiteral("export.png")), {}));
  CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);

  // Save As.
  CHECK(MainWindowTestAccess::save_document_to_path(window, copy_path));
  CHECK(active_file_is(window, copy_path));
  CHECK(open_again(window, copy_path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == canvas);

  // Rename File, before and after another program's change: the rename neither looks like a
  // change nor hides one.
  const auto rename_to = [&](const QString& stem) {
    when_dialog_visible(QStringLiteral("patchyRenameFileDialog"), [stem](QDialog& dialog) {
      auto* edit = dialog.findChild<QLineEdit*>(QStringLiteral("renameFileNameEdit"));
      auto* buttons = dialog.findChild<QDialogButtonBox*>();
      CHECK(edit != nullptr && buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr);
      edit->setText(stem);
      buttons->button(QDialogButtonBox::Ok)->click();
    });
    CHECK(trigger_tab_menu_action(window, tabs->indexOf(MainWindowTestAccess::canvas(window)),
                                  QStringLiteral("documentTabRenameFileAction")));
  };
  rename_to(QStringLiteral("final"));
  CHECK(active_file_is(window, renamed_path) && QFileInfo::exists(renamed_path));
  CHECK(open_again(window, renamed_path).prompts.empty());
  set_modified_time(renamed_path, modified_time(renamed_path).addSecs(5));
  rename_to(QStringLiteral("final 2"));
  const auto renamed_again = temp.filePath(QStringLiteral("final 2.psd"));
  CHECK(active_file_is(window, renamed_again));
  CHECK(open_again(window, renamed_again, {Answer::Keep}).prompts.size() == 1);

  // The tab menu's Reopen Document loads the new version into the same tab.
  CHECK(trigger_tab_menu_action(window, tabs->indexOf(MainWindowTestAccess::canvas(window)),
                                QStringLiteral("documentTabReopenAction")));
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(open_again(window, renamed_again).prompts.empty());

  // So does Revert.
  set_modified_time(renamed_again, modified_time(renamed_again).addSecs(5));
  require_action(window, "fileRevertAction")->trigger();
  QApplication::processEvents();
  CHECK(open_again(window, renamed_again).prompts.empty());
}

// Two writes over an open document's own file that do not count as its save. A flattened copy
// saved over it (a script's saveAs or Save As without layers) is Patchy's own save and never
// asks; an export over it does, like any other program's write.
void ui_changed_file_flattened_copy_and_export_over_the_open_file() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  set_modified_time(path, modified_time(path).addSecs(-3600));
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::save_document_to_path_flatten_confirmed(window, path, {}));
  CHECK(MainWindowTestAccess::active_session_is_modified(window));  // a copy: the layers stay unsaved
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == canvas);

  set_modified_time(path, modified_time(path).addSecs(-3600));
  CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);
  CHECK(MainWindowTestAccess::save_document_to_path_flatten_confirmed(window, path, {}));
  CHECK(open_again(window, path).prompts.empty());

  set_modified_time(path, modified_time(path).addSecs(-3600));
  CHECK(MainWindowTestAccess::export_document_to_path(window, path, {}));
  const auto prompts = open_again(window, path, {Answer::Keep}).prompts;
  CHECK(prompts.size() == 1);
  CHECK(layer_count(window) == 2);
}

// Several documents can show one file. When the first no longer matches the disk but another
// does (here a Save As onto the open file), opening the file shows that one and asks nothing.
void ui_changed_file_prefers_a_document_that_matches_the_disk() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.psd"));
  MainWindow window;
  show_window(window);
  CHECK(MainWindowTestAccess::save_document_to_path(window, path));
  set_modified_time(path, modified_time(path).addSecs(-3600));
  MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  // The window's first document saved the file an hour "later" than it is dated now, so
  // only the second one matches it.
  auto* second = MainWindowTestAccess::canvas(window);
  auto* tabs = document_tabs(window);
  CHECK(tabs != nullptr && tabs->count() == 2);
  tabs->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::canvas(window) != second);
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == second);

  // A third document saved onto the file is the one that matches from then on.
  MainWindowTestAccess::create_document(window, 40, 30);
  QApplication::processEvents();
  auto* third = MainWindowTestAccess::canvas(window);
  CHECK(MainWindowTestAccess::save_document_to_path(window, path));
  tabs->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == third);
}

// A file that no longer reads: Reload reports it and the old document, edits included, is
// still there. The next open asks again.
void ui_changed_file_that_does_not_open_keeps_the_document() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);
  const auto sessions = MainWindowTestAccess::session_count(window);
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  const auto layers = layer_count(window);
  {
    const auto later = modified_time(path).addSecs(5);
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("not a picture any more");
    file.close();
    set_modified_time(path, later);
  }
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto outcome = open_again(window, path, {Answer::Reload});
    CHECK(outcome.prompts.size() == 1);
    CHECK(outcome.open_failed_box);
    CHECK(MainWindowTestAccess::canvas(window) == canvas);
    CHECK(MainWindowTestAccess::session_count(window) == sessions);
    CHECK(layer_count(window) == layers);
    CHECK(MainWindowTestAccess::active_session_is_modified(window));
  }
}

// A file that is gone, is a folder now, or cannot be read is not a changed file, and a file
// that goes away while the prompt is up leaves the document open.
void ui_changed_file_missing_or_unreadable_only_switches() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);
  const auto sessions = MainWindowTestAccess::session_count(window);

  change_on_disk(path, kNewColor);
  const auto gone = open_again(window, path, {Answer::Reload}, [&](QMessageBox&) { CHECK(QFile::remove(path)); });
  CHECK(gone.prompts.size() == 1);
  CHECK(!gone.open_failed_box);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("no longer on disk")));
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(document_color(window) == kOldColor);

  MainWindowTestAccess::create_default_document(window);
  QApplication::processEvents();
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("poster.png is already open")));
  CHECK(MainWindowTestAccess::session_count(window) == sessions + 1);

  CHECK(QDir().mkdir(path));
  CHECK(open_again(window, path).prompts.empty());
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(QDir().rmdir(path));

  write_image(path, kNewColor);
  set_modified_time(path, modified_time(path).addSecs(60));
#ifndef Q_OS_WIN
  CHECK(QFile::setPermissions(path, QFileDevice::WriteOwner));
  if (!QFileInfo(path).isReadable()) {  // root reads everything
    CHECK(open_again(window, path).prompts.empty());
    CHECK(MainWindowTestAccess::canvas(window) == canvas);
  }
  CHECK(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
#endif
  CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);
}

// Documents Reload cannot replace only come forward: a linked Smart Object's contents tab, a
// document whose own Smart Object contents are open, and one with no recorded version of its
// file (a recovered document, whose pixels never came from it).
void ui_changed_file_documents_that_cannot_reload_only_switch() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());

  // Smart Object contents open: a message instead of a Reload that would be refused.
  {
    const auto path = temp.filePath(QStringLiteral("parent.psd"));
    MainWindow window;
    show_window(window);
    const auto layer_id = open_smart_object_fixture(window);
    CHECK(MainWindowTestAccess::save_document_to_path(window, path));
    auto* parent = MainWindowTestAccess::canvas(window);
    MainWindowTestAccess::document(window).set_active_layer(layer_id);
    MainWindowTestAccess::open_smart_object_contents(window);
    QApplication::processEvents();
    CHECK(MainWindowTestAccess::active_session_is_smart_object_child(window));
    auto* child = MainWindowTestAccess::canvas(window);
    set_modified_time(path, modified_time(path).addSecs(5));
    CHECK(open_again(window, path).prompts.empty());
    CHECK(MainWindowTestAccess::canvas(window) == parent);
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("smart object contents")));
    // Closed, the same open asks.
    auto* tabs = document_tabs(window);
    CHECK(tabs != nullptr && MainWindowTestAccess::close_document_tab(window, tabs->indexOf(child)));
    CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);
  }

  // A linked Smart Object's contents tab shows the linked file itself.
  {
    const auto linked = temp.filePath(QStringLiteral("linked.png"));
    MainWindow window;
    show_window(window);
    const auto layer_id = open_smart_object_fixture(window);
    convert_fixture_source_to_external(window, layer_id, linked);
    MainWindowTestAccess::document(window).set_active_layer(layer_id);
    MainWindowTestAccess::open_smart_object_contents(window);
    QApplication::processEvents();
    CHECK(MainWindowTestAccess::active_session_is_smart_object_child(window));
    auto* child = MainWindowTestAccess::canvas(window);
    CHECK(active_file_is(window, linked));
    CHECK(MainWindowTestAccess::save_document(window));
    CHECK(open_again(window, linked).prompts.empty());
    set_modified_time(linked, modified_time(linked).addSecs(5));
    CHECK(open_again(window, linked).prompts.empty());
    CHECK(MainWindowTestAccess::canvas(window) == child);
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("linked.png is already open")));
  }

  // No recorded version until the first save.
  {
    const auto path = temp.filePath(QStringLiteral("recovered.psd"));
    MainWindow window;
    show_window(window);
    CHECK(MainWindowTestAccess::save_document_to_path(window, path));
    auto copy = MainWindowTestAccess::document(window);
    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
    window.add_document_session(std::move(copy), QStringLiteral("recovered.psd (Recovered)"), path);
    QApplication::processEvents();
    set_modified_time(path, modified_time(path).addSecs(5));
    CHECK(open_again(window, path).prompts.empty());
    CHECK(MainWindowTestAccess::save_document(window));
    CHECK(open_again(window, path).prompts.empty());
    set_modified_time(path, modified_time(path).addSecs(-3600));
    CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);
  }
}

// A floating document: its window comes forward, Keep leaves it floating, and Reload gives
// the new version a tab (Revert's behavior).
void ui_changed_file_floating_document_reloads_into_a_tab() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  auto* tabs = document_tabs(window);
  CHECK(tabs != nullptr);
  auto* other = MainWindowTestAccess::canvas(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);
  const auto sessions = MainWindowTestAccess::session_count(window);
  MainWindowTestAccess::float_active_document(window);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_is_floated(window));
  MainWindowTestAccess::activate_canvas(window, other);
  change_on_disk(path, kNewColor);

  const auto kept = open_again(window, path, {Answer::Keep}).prompts;
  CHECK(kept.size() == 1 && kept[0].active_path.endsWith(QStringLiteral("poster.png")));
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(MainWindowTestAccess::active_session_is_floated(window));

  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  CHECK(MainWindowTestAccess::canvas(window) != canvas);
  CHECK(document_color(window) == kNewColor);
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  CHECK(!MainWindowTestAccess::active_session_is_floated(window));
  CHECK(tabs->indexOf(MainWindowTestAccess::canvas(window)) == tabs->count() - 1);
}

// Files opened together (a second launch here; File > Open and drops take the same path) all
// open first. Then each changed one asks with its own tab in front, and the batch ends on
// the tab it landed on. Open Folder keeps skipping open images without asking.
void ui_changed_file_several_files_ask_one_at_a_time() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto first = temp.filePath(QStringLiteral("first.png"));
  const auto second = temp.filePath(QStringLiteral("second.png"));
  const auto unchanged = temp.filePath(QStringLiteral("unchanged.png"));
  const auto fresh = temp.filePath(QStringLiteral("z-fresh.png"));
  for (const auto& path : {first, second, unchanged}) {
    write_image(path, kOldColor);
  }
  MainWindow window;
  show_window(window);
  for (const auto& path : {first, second, unchanged}) {
    MainWindowTestAccess::open_document_path_as_user(window, path);
    QApplication::processEvents();
  }
  write_image(fresh, QColor(20, 20, 20));
  change_on_disk(first, kNewColor);
  change_on_disk(second, kNewColor);
  const auto sessions = MainWindowTestAccess::session_count(window);

  std::size_t sessions_at_first_prompt = 0;
  const auto prompts = run_open(
                           window,
                           [&] { window.activate_for_second_instance({first, unchanged, second, fresh}); },
                           {Answer::Reload, Answer::Keep},
                           [&](QMessageBox&) {
                             if (sessions_at_first_prompt == 0) {
                               sessions_at_first_prompt = MainWindowTestAccess::session_count(window);
                             }
                           })
                           .prompts;
  CHECK(prompts.size() == 2);
  if (prompts.size() != 2) {
    return;
  }
  CHECK(sessions_at_first_prompt == sessions + 1);  // the new file was open before anything asked
  CHECK(prompts[0].text.contains(QStringLiteral("first.png")));
  CHECK(prompts[0].active_path.endsWith(QStringLiteral("first.png")));
  CHECK(prompts[1].text.contains(QStringLiteral("second.png")));
  CHECK(prompts[1].active_path.endsWith(QStringLiteral("second.png")));
  CHECK(active_file_is(window, fresh));
  CHECK(MainWindowTestAccess::session_count(window) == sessions + 1);

  // The first was reloaded, the second was kept and still differs from its file.
  CHECK(open_again(window, first).prompts.empty());
  CHECK(document_color(window) == kNewColor);
  CHECK(run_open(window, [&] { (void)MainWindowTestAccess::open_folder_path(window, temp.path()); }).prompts.empty());
  CHECK(MainWindowTestAccess::session_count(window) == sessions + 1);
  CHECK(open_again(window, second, {Answer::Keep}).prompts.size() == 1);
  CHECK(document_color(window) == kOldColor);
}

// Nobody is there to answer: unattended runs and running scripts never ask and never reload.
// app.open still returns a new document. While another dialog is up the file's document
// only comes forward, because that dialog may be about to act on the one Reload would close.
void ui_changed_file_never_asks_in_scripts_unattended_runs_or_behind_a_dialog() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);
  const auto sessions = MainWindowTestAccess::session_count(window);
  change_on_disk(path, kNewColor);

  window.set_cli_automation_mode(true);
  CHECK(open_again(window, path).prompts.empty());
  window.set_cli_automation_mode(false);
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(document_color(window) == kOldColor);

  auto& host = window.script_engine_host();
  {
    patchy::ui::ScriptEngineHost::RunOptions options;
    options.name = QStringLiteral("changed-file-wait");
    (void)host.run_source(QStringLiteral("setTimeout(function () {}, 400);"), std::move(options));
    CHECK(host.run_active());
    CHECK(open_again(window, path).prompts.empty());
    CHECK(MainWindowTestAccess::canvas(window) == canvas);
    CHECK(process_events_until([&] { return !host.run_active(); }, 10000));
  }
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  {
    patchy::ui::ScriptEngineHost::RunOptions options;
    options.name = QStringLiteral("changed-file-open");
    options.args = {QStringLiteral("file=") + path};
    const auto prompts = run_open(window, [&] {
                           (void)host.run_source(
                               QStringLiteral("var opened = app.open(patchy.args.file); opened.close();"),
                               std::move(options));
                           CHECK(process_events_until([&] { return !host.run_active(); }, 10000));
                         }).prompts;
    CHECK(prompts.empty());
    CHECK(!host.last_run_had_error());
  }
  CHECK(MainWindowTestAccess::session_count(window) == sessions);

  {
    QMessageBox other(&window);
    other.setText(QStringLiteral("Another question"));
    other.setModal(true);
    other.show();
    QApplication::processEvents();
    CHECK(QApplication::activeModalWidget() == &other);
    CHECK(run_open(window, [&] { window.activate_for_second_instance({path}); }).prompts.empty());
    CHECK(other.isVisible());
    other.reject();
    QApplication::processEvents();
  }
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  MainWindowTestAccess::activate_canvas(window, canvas);
  CHECK(document_color(window) == kOldColor);
  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  CHECK(document_color(window) == kNewColor);
}

// The Home Screen's picture of the file is the file's, never the outdated document's: not
// when Keep leaves that document open and it closes, and not after Reload.
void ui_changed_file_home_screen_picture_is_the_files() {
  RecentRestorers restorers;
  SettingsValueRestorer grid{QStringLiteral("startPanel/recentFilesGridView")};
  patchy::ui::set_stored_start_panel_recent_grid_view(true);
  patchy::ui::app_settings().sync();
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("poster.png"));
  const auto cache_file = patchy::ui::recent_thumbnail_cache_file(path);
  write_image(path, kOldColor, QSize(320, 200));
  MainWindow window;
  show_window(window);
  const auto picture_is = [&cache_file](QColor expected) {
    QImage stored;
    if (!stored.load(cache_file, "PNG")) {
      return false;
    }
    const auto actual = stored.pixelColor(stored.width() / 2, stored.height() / 2);
    return std::abs(actual.red() - expected.red()) < 12 && std::abs(actual.green() - expected.green()) < 12 &&
           std::abs(actual.blue() - expected.blue()) < 12;
  };
  MainWindowTestAccess::open_document_path_as_user(window, path);
  CHECK(process_events_until([&] { return picture_is(kOldColor); }, 10000));

  change_on_disk(path, kNewColor, QSize(320, 200));
  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  CHECK(process_events_until([&] { return picture_is(kNewColor); }, 10000));
  process_events_for(600);  // the last capture retries of the closed document
  CHECK(picture_is(kNewColor));

  const QColor newest(30, 160, 60);
  change_on_disk(path, newest, QSize(320, 200));
  CHECK(open_again(window, path, {Answer::Keep}).prompts.size() == 1);
  CHECK(document_color(window) == kNewColor);
  auto* tabs = document_tabs(window);
  CHECK(tabs != nullptr);
  CHECK(MainWindowTestAccess::close_document_tab(window, tabs->indexOf(MainWindowTestAccess::canvas(window))));
  CHECK(process_events_until([&] { return picture_is(newest); }, 10000));
  process_events_for(600);
  CHECK(picture_is(newest));
  QFile::remove(cache_file);
}

void ui_unicode_changed_file_reloads() {
  RecentRestorers restorers;
  const auto dir = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"changed-file")));
  const auto stem = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem));
  const auto path = QDir(dir).filePath(stem + QStringLiteral(".png"));
  write_image(path, kOldColor);
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(open_again(window, QDir::toNativeSeparators(path)).prompts.empty());
  CHECK(MainWindowTestAccess::save_document(window));
  CHECK(open_again(window, path).prompts.empty());
  change_on_disk(path, kNewColor);
  const auto kept = open_again(window, QDir::toNativeSeparators(path), {Answer::Keep}).prompts;
  CHECK(kept.size() == 1);
  CHECK(!kept.empty() && kept[0].text.contains(QFileInfo(path).fileName()));
  CHECK(MainWindowTestAccess::canvas(window) == canvas);
  CHECK(open_again(window, path, {Answer::Reload}).prompts.size() == 1);
  CHECK(document_color(window) == kNewColor);
  CHECK(active_file_is(window, path));
  CHECK(open_again(window, path).prompts.empty());
}

// Review captures: the open file was changed on disk and is opened again, without and with
// unsaved changes, in Dark and Light. Before the prompt existed the same steps showed the old
// document and "is already open" alone.
void ui_changed_file_review_captures() {
  RecentRestorers restorers;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  ColorSchemeRestorer restore_scheme;
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(scheme);
    const std::string suffix = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    const auto path = temp.filePath(QStringLiteral("poster.png"));
    write_image(path, kOldColor, QSize(640, 420));
    MainWindow window;
    show_window_empty(window);
    MainWindowTestAccess::open_document_path_as_user(window, path);
    process_events_for(300);
    change_on_disk(path, kNewColor, QSize(640, 420));

    // The window with the prompt over it, as it stands. The Properties panel's File line
    // shows a folder of the machine that made the picture, so it is left out.
    const auto capture = [&](const std::string& name, QMessageBox* box) {
      if (auto* file_line = window.findChild<QWidget*>(QStringLiteral("documentPathLabel")); file_line != nullptr) {
        file_line->hide();
      }
      QImage picture = window.grab().toImage();
      if (box != nullptr) {
        save_widget_artifact(name + "_prompt_" + suffix, *box);
        const auto shown = box->grab().toImage();
        QPainter painter(&picture);
        painter.drawImage(QRect((window.width() - box->width()) / 2, (window.height() - box->height()) / 2,
                                box->width(), box->height()),
                          shown);
      }
      std::filesystem::create_directories("test-artifacts");
      CHECK(picture.save(QStringLiteral("test-artifacts/%1_window_%2.png")
                             .arg(QString::fromStdString(name), QString::fromStdString(suffix))));
    };
    const auto open_and_capture = [&](const std::string& name) {
      bool captured = false;
      (void)open_again(window, path, {Answer::Keep}, [&](QMessageBox& box) {
        captured = true;
        capture(name, &box);
      });
      if (!captured) {
        capture(name, nullptr);
      }
    };
    open_and_capture("changed_file_clean");
    require_action(window, "layerNewAction")->trigger();
    QApplication::processEvents();
    open_and_capture("changed_file_unsaved");
    MainWindowTestAccess::mark_active_session_saved(window);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> changed_file_reload_tests() {
  return {
      {"ui_changed_file_asks_reload_or_keep", ui_changed_file_asks_reload_or_keep},
      {"ui_changed_file_with_unsaved_changes_warns_and_keeps",
       ui_changed_file_with_unsaved_changes_warns_and_keeps},
      {"ui_changed_file_own_saves_and_renames_never_ask", ui_changed_file_own_saves_and_renames_never_ask},
      {"ui_changed_file_flattened_copy_and_export_over_the_open_file",
       ui_changed_file_flattened_copy_and_export_over_the_open_file},
      {"ui_changed_file_prefers_a_document_that_matches_the_disk",
       ui_changed_file_prefers_a_document_that_matches_the_disk},
      {"ui_changed_file_that_does_not_open_keeps_the_document",
       ui_changed_file_that_does_not_open_keeps_the_document},
      {"ui_changed_file_missing_or_unreadable_only_switches", ui_changed_file_missing_or_unreadable_only_switches},
      {"ui_changed_file_documents_that_cannot_reload_only_switch",
       ui_changed_file_documents_that_cannot_reload_only_switch},
      {"ui_changed_file_floating_document_reloads_into_a_tab",
       ui_changed_file_floating_document_reloads_into_a_tab},
      {"ui_changed_file_several_files_ask_one_at_a_time", ui_changed_file_several_files_ask_one_at_a_time},
      {"ui_changed_file_never_asks_in_scripts_unattended_runs_or_behind_a_dialog",
       ui_changed_file_never_asks_in_scripts_unattended_runs_or_behind_a_dialog},
      {"ui_changed_file_home_screen_picture_is_the_files", ui_changed_file_home_screen_picture_is_the_files},
      {"ui_unicode_changed_file_reloads", ui_unicode_changed_file_reloads},
      {"ui_changed_file_review_captures", ui_changed_file_review_captures},
  };
}
