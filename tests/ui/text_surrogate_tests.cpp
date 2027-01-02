// Emoji and rare ideographs in a PSD's type layers through an edit (desk local-104): each is two UTF-16
// units in the file, and the text editor must get them as one character.

#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QTextCursor>
#include <QTextEdit>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;

namespace {

const patchy::Layer& layer_named(const patchy::Document& document, std::string_view name) {
  const auto found = std::find_if(document.layers().begin(), document.layers().end(),
                                  [name](const patchy::Layer& layer) { return layer.name() == name; });
  CHECK(found != document.layers().end());
  return *found;
}

QString text_of(const patchy::Layer& layer) {
  return QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataText));
}

// The letters of a layer that are `size` pixels high.
QString letters_sized(const patchy::Layer& layer, long size) {
  QString letters;
  for (const auto& run : patchy::psd::text_style_runs_from_layer(layer)) {
    if (std::lround(run.size) == size) {
      letters += text_of(layer).mid(run.start, run.length);
    }
  }
  return letters;
}

// Clicks into the layer with the Type tool, as a user does.
QTextEdit* edit_layer(patchy::ui::MainWindow& window, std::string_view name) {
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto bounds = layer_named(std::as_const(MainWindowTestAccess::document(window)), name).bounds();
  const auto hit =
      canvas->widget_position_for_document_point(QPoint(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  return editor;
}

void commit_edit(patchy::ui::MainWindow& window) {
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
}

void ui_text_surrogates_survive_an_edit_and_a_save() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* layer;
    QString text;
    QString big;  // the letters after the emoji that have a size of their own
  };
  const std::vector<Case> cases{
      {"runs", QStringLiteral("Hi \U0001F628 red AV"), QStringLiteral("red")},
      {"joined",
       QStringLiteral("a\U0001F44D\U0001F3FDb\U0001F469\u200D\U0001F469\u200D\U0001F467c\U0001F1EF\U0001F1F5 end"),
       QStringLiteral("end")},
      {"rare", QStringLiteral("\U00020BB7\u91CE\u5BB6 end"), QStringLiteral("end")},
  };
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(patchy::psd::DocumentIo::read_file(
                                  patchy::test::committed_psd_fixture_path("photoshop-text-surrogates.psd")),
                              QStringLiteral("Photoshop Emoji"));
  QApplication::processEvents();
  for (const auto& item : cases) {
    auto* editor = edit_layer(window, item.layer);
    if (editor == nullptr) return;
    CHECK(editor->toPlainText() == item.text);
    // At the front, so every run behind it moves.
    QTextCursor cursor(editor->document());
    cursor.movePosition(QTextCursor::Start);
    editor->setTextCursor(cursor);
    editor->insertPlainText(QStringLiteral("Z"));
    commit_edit(window);
    const auto& edited = layer_named(std::as_const(MainWindowTestAccess::document(window)), item.layer);
    CHECK(text_of(edited) == QStringLiteral("Z") + item.text);
    CHECK(letters_sized(edited, 44) == item.big);
  }
  ensure_artifact_dir();
  save_widget_artifact("ui_text_surrogates_edited", *require_canvas(window));
  const auto path = QFileInfo(QStringLiteral("test-artifacts/text-surrogates-edited.psd")).absoluteFilePath();
  patchy::psd::DocumentIo::write_layered_rgb8_file(MainWindowTestAccess::document(window),
                                                   patchy::ui::to_filesystem_path(path));

  patchy::ui::MainWindow reopened;
  show_window(reopened);
  reopened.add_document_session(patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(path)),
                                QStringLiteral("Reopened Emoji"), path);
  QApplication::processEvents();
  for (const auto& item : cases) {
    const auto& layer = layer_named(std::as_const(MainWindowTestAccess::document(reopened)), item.layer);
    CHECK(text_of(layer) == QStringLiteral("Z") + item.text);
    CHECK(letters_sized(layer, 44) == item.big);
    auto* editor = edit_layer(reopened, item.layer);
    if (editor == nullptr) return;
    CHECK(editor->toPlainText() == QStringLiteral("Z") + item.text);
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
  }
}

}  // namespace

std::vector<patchy::test::TestCase> text_surrogate_tests() {
  return {
      {"ui_text_surrogates_survive_an_edit_and_a_save", ui_text_surrogates_survive_an_edit_and_a_save},
  };
}
