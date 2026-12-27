// The Type tool starts the next launch with the font and style the user last used (GitHub issue
// 884; docs/tool-options.md, "The Type tool's font"). "The next launch" is a second MainWindow
// built from the same settings store. Stored: picks, and new text committed in a font. Never
// stored: what the options bar only mirrors from a text layer, a script's text, the stress
// test's text. The size starts at its default.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_buffer.hpp"
#include "core/text_warp.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/font_family_filters.hpp"
#include "ui/font_picker.hpp"
#include "ui/main_window.hpp"
#include "ui/text_font_service.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontDatabase>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QPushButton>
#include <QTest>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolBar>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using patchy::test::ui::require_action;
using patchy::test::ui::require_canvas;
using patchy::test::ui::send_key;
using patchy::test::ui::send_mouse;
using patchy::test::ui::SettingsValueRestorer;
using patchy::test::ui::show_window;
using patchy::test::ui::ShownWindowFixture;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

const QString kFamilyKey = QStringLiteral("tools/textFontFamily");
const QString kStyleKey = QStringLiteral("tools/textFontStyle");
// Two families with a Regular and a Bold face that ship in the source tree, so every platform
// has them; neither is a default font anywhere.
const QString kPicked = QStringLiteral("Montserrat");
const QString kOther = QStringLiteral("Carlito");

// Starts with no stored font and puts the user-visible keys these tests write back.
std::list<SettingsValueRestorer> clean_type_font_settings() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file : {"montserrat/Montserrat-Regular.ttf", "montserrat/Montserrat-Bold.ttf",
                             "carlito/Carlito-Regular.ttf", "carlito/Carlito-Bold.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
  std::list<SettingsValueRestorer> restorers;
  auto settings = patchy::ui::app_settings();
  for (const auto& key :
       {kFamilyKey, kStyleKey, QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey),
        QString::fromLatin1(patchy::ui::kFontPickerStyleFilterKey),
        QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey),
        QString::fromLatin1(patchy::ui::kFontPickerFavoritesOnlyKey)}) {
    restorers.emplace_back(key);
    settings.remove(key);
  }
  settings.sync();
  return restorers;
}

struct StoredFont {
  bool present{false};
  QString family;
  QString style;
  bool operator==(const StoredFont&) const = default;
};

StoredFont stored_font() {
  const auto settings = patchy::ui::app_settings();
  return {settings.contains(kFamilyKey), settings.value(kFamilyKey).toString(), settings.value(kStyleKey).toString()};
}

void store_font(const QVariant& family, const QVariant& style) {
  auto settings = patchy::ui::app_settings();
  settings.setValue(kFamilyKey, family);
  settings.setValue(kStyleKey, style);
  settings.sync();
}

struct TypeBar {
  patchy::ui::FontPickerCombo* font{nullptr};
  QComboBox* style{nullptr};
  QDoubleSpinBox* size{nullptr};

  explicit TypeBar(MainWindow& window)
      : font(window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"))),
        style(window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"))),
        size(window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"))) {
    CHECK(font != nullptr && style != nullptr && size != nullptr);
  }
  [[nodiscard]] QString family() const { return font->currentFont().family(); }
  [[nodiscard]] QString face() const { return style->currentData().toString(); }
  [[nodiscard]] bool shows(const QString& family_name, const QString& face_name) const {
    return family() == family_name && font->row_family() == family_name && face() == face_name &&
           font->missing_family().isEmpty();
  }
};

QTextEdit* live_editor(CanvasWidget& canvas) {
  return canvas.findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
}

QTextEdit* open_session(CanvasWidget& canvas, QPoint document_point) {
  const auto widget_point = canvas.widget_position_for_document_point(document_point);
  send_mouse(canvas, QEvent::MouseButtonPress, widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  return live_editor(canvas);
}

void commit_session(CanvasWidget& canvas) {
  auto* editor = live_editor(canvas);
  CHECK(editor != nullptr);
  if (editor != nullptr) {
    send_key(*editor, Qt::Key_Return, Qt::ControlModifier);
  }
  QApplication::processEvents();
  (void)patchy::test::ui::wait_for_text_editor_closed(canvas, 1000);
  CHECK(live_editor(canvas) == nullptr);
}

void cancel_session(MainWindow& window) {
  auto* cancel = window.findChild<QPushButton*>(QStringLiteral("textCancelButton"));
  CHECK(cancel != nullptr && cancel->isVisible());
  if (cancel != nullptr) {
    cancel->click();
  }
  QApplication::processEvents();
}

void type_new_text(CanvasWidget& canvas, QPoint document_point, const QString& text) {
  auto* editor = open_session(canvas, document_point);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->selectAll();
  editor->insertPlainText(text);
  (void)patchy::test::ui::wait_for_text_editor_settled(canvas, 1000);
  commit_session(canvas);
}

// The user's way through the font list: open it, search, Enter.
void pick_font(TypeBar& bar, const QString& family) {
  bar.font->showPopup();
  QApplication::processEvents();
  QWidget* popup = nullptr;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QString::fromLatin1(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      popup = widget;
    }
  }
  CHECK(popup != nullptr);
  if (popup == nullptr) {
    return;
  }
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(search != nullptr && list != nullptr);
  search->setText(family);
  QApplication::processEvents();
  bool found = false;
  for (int row = 0; row < list->model()->rowCount() && !found; ++row) {
    const auto index = list->model()->index(row, 0);
    if (index.data(Qt::DisplayRole).toString() == family) {
      list->setCurrentIndex(index);
      found = true;
    }
  }
  CHECK(found);
  QTest::keyClick(search, Qt::Key_Return);
  QApplication::processEvents();
}

// The user's way through the closed style list: the arrow keys.
void step_style_to(TypeBar& bar, const QString& face) {
  const int target = bar.style->findData(face);
  CHECK(target >= 0);
  for (int guard = 0; guard < bar.style->count() && bar.style->currentIndex() != target; ++guard) {
    send_key(*bar.style, bar.style->currentIndex() < target ? Qt::Key_Down : Qt::Key_Up);
    QApplication::processEvents();
  }
  CHECK(bar.face() == face);
}

std::string layer_metadata(const patchy::Document& document, patchy::LayerId id, const char* key) {
  const auto* layer = document.find_layer(id);
  if (layer == nullptr) {
    return {};
  }
  const auto found = layer->metadata().find(key);
  return found == layer->metadata().end() ? std::string() : found->second;
}

bool first_run_bold(const patchy::Document& document, patchy::LayerId id) {
  const auto runs = QString::fromStdString(layer_metadata(document, id, patchy::kLayerMetadataTextRuns));
  for (const auto& line : runs.split(QLatin1Char('\n'))) {
    if (const auto fields = line.trimmed().split(QLatin1Char('\t')); fields.size() >= 7) {
      return fields[3].toInt() != 0;
    }
  }
  return false;
}

// A document as someone else's file: one text layer set in `family`, selected.
patchy::LayerId open_document_with_text(MainWindow& window, const QString& family) {
  patchy::Document built(520, 360, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("Background", patchy::test::ui::solid_pixels(520, 360, patchy::PixelFormat::rgba8(),
                                                                     QColor(Qt::white)));
  patchy::Layer layer(built.allocate_layer_id(), "Theirs",
                      patchy::test::ui::solid_pixels(1, 1, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto id = layer.id();
  layer.set_bounds(patchy::Rect{40, 40, 1, 1});
  layer.metadata()[patchy::kLayerMetadataText] = "Theirs";
  layer.metadata()[patchy::kLayerMetadataTextSize] = "48";
  layer.metadata()[patchy::kLayerMetadataTextColor] = "#101010";
  layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  built.add_layer(std::move(layer));
  built.set_active_layer(id);
  window.add_document_session(std::move(built), QStringLiteral("TheirFile"));
  auto& document = MainWindowTestAccess::document(window);
  // An identity warp is a plain render: real bounds and pixels for the text sessions.
  CHECK(MainWindowTestAccess::apply_text_warp(window, *document.find_layer(id), patchy::TextWarp{}));
  MainWindowTestAccess::refresh_layer_ui(window);
  return id;
}

void select_layer(MainWindow& window, const QString& name) {
  auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(list != nullptr);
  list->setCurrentItem(patchy::test::ui::require_layer_item(*list, name), QItemSelectionModel::ClearAndSelect);
  QApplication::processEvents();
}

void use_type_tool(MainWindow& window, const char* action = "toolTypeAction") {
  require_action(window, action)->trigger();
  QApplication::processEvents();
}

void save_options_bar(MainWindow& window, const std::string& name) {
  auto* bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
  CHECK(bar != nullptr);
  if (bar != nullptr) {
    patchy::test::ui::save_widget_artifact(name, *bar);
  }
}

// `font_data` with a `name` table that calls it `family` (Regular) in every record.
QByteArray font_named(QByteArray font_data, const QString& family) {
  const auto put16 = [](QByteArray& out, quint32 value) {
    out.append(static_cast<char>((value >> 8U) & 0xFFU));
    out.append(static_cast<char>(value & 0xFFU));
  };
  const std::vector<std::pair<quint32, QString>> names = {
      {1U, family}, {2U, QStringLiteral("Regular")}, {4U, family}, {6U, QStringLiteral("PatchyTypeMemory")}};
  QByteArray table;
  QByteArray strings;
  put16(table, 0U);
  put16(table, static_cast<quint32>(names.size()));
  put16(table, static_cast<quint32>(6U + names.size() * 12U));
  for (const auto& [id, text] : names) {
    QByteArray encoded;
    for (const auto unit : text) {
      put16(encoded, unit.unicode());
    }
    put16(table, 3U);
    put16(table, 1U);
    put16(table, 0x0409U);
    put16(table, id);
    put16(table, static_cast<quint32>(encoded.size()));
    put16(table, static_cast<quint32>(strings.size()));
    strings += encoded;
  }
  table += strings;
  while (font_data.size() % 4 != 0) {
    font_data.append('\0');
  }
  const auto offset = static_cast<quint32>(font_data.size());
  const auto read16 = [&font_data](qsizetype at) {
    return (static_cast<quint32>(static_cast<unsigned char>(font_data.at(at))) << 8U) |
           static_cast<quint32>(static_cast<unsigned char>(font_data.at(at + 1)));
  };
  const auto write32 = [&font_data](qsizetype at, quint32 value) {
    for (int byte = 0; byte < 4; ++byte) {
      font_data[at + byte] = static_cast<char>((value >> (24U - 8U * static_cast<quint32>(byte))) & 0xFFU);
    }
  };
  const auto tables = read16(4);
  for (quint32 index = 0; index < tables; ++index) {
    const auto entry = static_cast<qsizetype>(12U + index * 16U);
    if (font_data.mid(entry, 4) == QByteArrayLiteral("name")) {
      write32(entry + 8, offset);
      write32(entry + 12, static_cast<quint32>(table.size()));
      return font_data + table;
    }
  }
  return {};
}

void ui_type_font_restores_on_next_launch() {
  const auto restorers = clean_type_font_settings();
  double default_size = 0.0;
  // Checked last, so a run that stores nothing still leaves both pictures of the bar.
  StoredFont after_family_pick;
  StoredFont after_style_pick;
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    use_type_tool(window);
    TypeBar bar(window);
    CHECK(bar.shows(patchy::ui::default_text_family(), QString()));
    CHECK(!stored_font().present);
    default_size = bar.size->value();

    pick_font(bar, kPicked);
    after_family_pick = stored_font();
    step_style_to(bar, QStringLiteral("Bold"));
    after_style_pick = stored_font();
    bar.size->setValue(default_size * 2.0);
    MainWindowTestAccess::save_tool_settings(window);
    CHECK(canvas->tool() == patchy::ui::CanvasTool::Text);
    save_options_bar(window, "issue_884_bar_before_quitting");
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    TypeBar bar(window);
    save_options_bar(window, "issue_884_bar_next_launch");
    CHECK((after_family_pick == StoredFont{true, kPicked, QString()}));
    CHECK((after_style_pick == StoredFont{true, kPicked, QStringLiteral("Bold")}));
    CHECK(canvas->tool() == patchy::ui::CanvasTool::Text);
    CHECK(bar.shows(kPicked, QStringLiteral("Bold")));
    // Font and style only: the size is a fresh launch's.
    CHECK(std::abs(bar.size->value() - default_size) < 0.001);
    // New text is set in the remembered face, and the picker's state is what a second launch gets.
    type_new_text(*canvas, QPoint(60, 120), QStringLiteral("Next launch"));
    patchy::test::ui::save_widget_artifact("issue_884_window_next_launch", window);
    const auto& document = std::as_const(MainWindowTestAccess::document(window));
    const auto id = document.active_layer_id().value_or(patchy::LayerId{});
    CHECK(layer_metadata(document, id, patchy::kLayerMetadataTextFont) == kPicked.toStdString());
    CHECK(first_run_bold(document, id));
    CHECK((stored_font() == StoredFont{true, kPicked, QStringLiteral("Bold")}));
  }
}

// Selecting a text layer of an opened file, opening it, editing its words and leaving an
// untouched placeholder all show that layer's font in the bar and store nothing.
void ui_type_font_memory_ignores_the_font_of_an_opened_file() {
  const auto restorers = clean_type_font_settings();
  store_font(kPicked, QStringLiteral("Bold"));
  const StoredFont mine{true, kPicked, QStringLiteral("Bold")};
  {
    // The launch opens the file as its first document, its text layer selected.
    MainWindow window;
    CHECK(TypeBar(window).shows(kPicked, QStringLiteral("Bold")));
    const auto id = open_document_with_text(window, kOther);
    show_window(window);
    auto* canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    use_type_tool(window);
    auto& document = MainWindowTestAccess::document(window);
    TypeBar bar(window);
    CHECK(bar.shows(kOther, QString()));
    CHECK(layer_metadata(document, id, patchy::kLayerMetadataTextFont) == kOther.toStdString());
    CHECK(stored_font() == mine);

    select_layer(window, QStringLiteral("Background"));
    select_layer(window, QStringLiteral("Theirs"));
    CHECK(bar.shows(kOther, QString()));
    CHECK(stored_font() == mine);

    const auto bounds = std::as_const(document).find_layer(id)->bounds();
    auto* editor = open_session(*canvas, QPoint(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2));
    CHECK(editor != nullptr && editor->property("patchy.editingLayerId").toULongLong() == id);
    if (editor == nullptr) {
      return;
    }
    editor->moveCursor(QTextCursor::Start);
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(QStringLiteral(" words"));
    commit_session(*canvas);
    CHECK(layer_metadata(document, id, patchy::kLayerMetadataText) == "Theirs words");
    CHECK(stored_font() == mine);

    // A stray click with the Type tool: the "Type" placeholder, committed as it is.
    CHECK(open_session(*canvas, QPoint(60, 280)) != nullptr);
    commit_session(*canvas);
    CHECK(stored_font() == mine);
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    (void)canvas;
    CHECK(TypeBar(window).shows(kPicked, QStringLiteral("Bold")));
  }
}

// New text typed in the font the bar took from a layer is a use of that font, in the Type Mask
// tool too. The face stored is the one the text starts with, not of a word turned bold in it.
void ui_type_font_memory_follows_new_text() {
  const auto restorers = clean_type_font_settings();
  store_font(kPicked, QStringLiteral("Bold"));
  MainWindow window;
  (void)open_document_with_text(window, kOther);
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  use_type_tool(window);
  TypeBar bar(window);
  CHECK(bar.shows(kOther, QString()));

  auto* editor = open_session(*canvas, QPoint(60, 200));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("Mine now"));
  CHECK((stored_font() == StoredFont{true, kPicked, QStringLiteral("Bold")}));
  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  cursor.movePosition(QTextCursor::PreviousWord, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  MainWindowTestAccess::toggle_text_bold_face(window);
  CHECK((stored_font() == StoredFont{true, kOther, QStringLiteral("Bold")}));
  commit_session(*canvas);
  CHECK((stored_font() == StoredFont{true, kOther, QString()}));

  // Cancelled new text is not a use.
  store_font(kPicked, QString());
  editor = open_session(*canvas, QPoint(60, 300));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("Never mind"));
  cancel_session(window);
  QApplication::processEvents();
  CHECK((stored_font() == StoredFont{true, kPicked, QString()}));

  use_type_tool(window, "toolTypeMaskAction");
  CHECK(bar.family() == kOther);
  type_new_text(*canvas, QPoint(60, 300), QStringLiteral("Mask"));
  CHECK(canvas->has_selection());
  CHECK((stored_font() == StoredFont{true, kOther, QString()}));
}

// A pick that changes a selected text layer is a pick, and so is choosing the row already shown.
void ui_type_font_memory_takes_picks_on_a_selected_layer() {
  const auto restorers = clean_type_font_settings();
  MainWindow window;
  const auto id = open_document_with_text(window, kOther);
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  use_type_tool(window);
  auto& document = MainWindowTestAccess::document(window);
  TypeBar bar(window);
  CHECK(bar.shows(kOther, QString()));
  CHECK(!stored_font().present);

  pick_font(bar, kOther);
  CHECK((stored_font() == StoredFont{true, kOther, QString()}));
  step_style_to(bar, QStringLiteral("Bold"));
  CHECK(first_run_bold(document, id));
  CHECK((stored_font() == StoredFont{true, kOther, QStringLiteral("Bold")}));
  pick_font(bar, kPicked);
  CHECK(layer_metadata(document, id, patchy::kLayerMetadataTextFont) == kPicked.toStdString());
  CHECK(live_editor(*canvas) == nullptr);
  // The layer stays bold in its new family; the pair is what the bar shows for it.
  CHECK(bar.shows(kPicked, QStringLiteral("Bold")));
  CHECK((stored_font() == StoredFont{true, kPicked, QStringLiteral("Bold")}));

  // With a session open the pick goes to its text.
  const auto bounds = std::as_const(document).find_layer(id)->bounds();
  auto* editor = open_session(*canvas, QPoint(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  pick_font(bar, kOther);
  CHECK((stored_font() == StoredFont{true, kOther, QStringLiteral("Bold")}));
  cancel_session(window);
  QApplication::processEvents();
  CHECK(bar.shows(kPicked, QStringLiteral("Bold")));
  CHECK((stored_font() == StoredFont{true, kOther, QStringLiteral("Bold")}));
}

void ui_type_font_falls_back_to_the_default_when_not_usable() {
  const auto restorers = clean_type_font_settings();
  const auto fallback = patchy::ui::default_text_family();
  const auto next_launch_shows = [](const QString& family, const QString& face) {
    MainWindow window;
    TypeBar bar(window);
    // No missing-font marking: nothing names the font that is gone.
    return bar.shows(family, face) && bar.style->placeholderText().isEmpty();
  };
  const auto gone = QStringLiteral("Patchy Uninstalled Family");
  store_font(gone, QStringLiteral("Bold"));
  CHECK(next_launch_shows(fallback, QString()));
  // The next launch after the font comes back has it again.
  CHECK((stored_font() == StoredFont{true, gone, QStringLiteral("Bold")}));

  store_font(QString(), QStringLiteral("Bold"));
  CHECK(next_launch_shows(fallback, QString()));
  store_font(QStringList{kPicked, kOther}, 7);
  CHECK(next_launch_shows(fallback, QString()));
  store_font(42, QStringList{QStringLiteral("Bold"), QStringLiteral("Italic")});
  CHECK(next_launch_shows(fallback, QString()));
  store_font(QVariant(), QVariant());
  CHECK(next_launch_shows(fallback, QString()));

  // The family is there and the face is not: Regular, not the nearest bold.
  store_font(kPicked, QStringLiteral("Black Italic"));
  CHECK(next_launch_shows(kPicked, QString()));
  store_font(kPicked, QStringList{QStringLiteral("Bold"), QStringLiteral("Italic")});
  CHECK(next_launch_shows(kPicked, QString()));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(kStyleKey);
  }
  CHECK(next_launch_shows(kPicked, QString()));
}

// The reporter's fonts have Chinese family names.
void ui_type_font_with_a_chinese_name_restores() {
  const auto restorers = clean_type_font_settings();
  const auto family = QStringLiteral("\u8bb0\u4f4f\u7684\u5b57\u4f53, \u7c97");
  QFile source(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/lobster/Lobster-Regular.ttf"));
  CHECK(source.open(QIODevice::ReadOnly));
  const int registered = QFontDatabase::addApplicationFontFromData(font_named(source.readAll(), family));
  CHECK(registered >= 0);
  if (!QFontDatabase::applicationFontFamilies(registered).contains(family)) {
    // The offscreen platform on Windows lists fonts by FreeType's ASCII family name, question marks
    // here. The stored name still has to come through a launch that cannot use it.
    std::cout << "  note: this font database does not list the Chinese family name; only its storage is checked\n";
    store_font(family, QStringLiteral("Bold"));
    MainWindow window;
    CHECK(TypeBar(window).shows(patchy::ui::default_text_family(), QString()));
    CHECK((stored_font() == StoredFont{true, family, QStringLiteral("Bold")}));
    return;
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    (void)canvas;
    use_type_tool(window);
    TypeBar bar(window);
    pick_font(bar, family);
    CHECK((stored_font() == StoredFont{true, family, QString()}));
  }
  MainWindow window;
  CHECK(TypeBar(window).shows(family, QString()));
}

// Scripts and unattended runs neither store a font nor start with the stored one.
void ui_type_font_memory_leaves_out_scripts_and_unattended_runs() {
  const auto restorers = clean_type_font_settings();
  store_font(kPicked, QStringLiteral("Bold"));
  const StoredFont mine{true, kPicked, QStringLiteral("Bold")};
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    (void)canvas;
    CHECK(patchy::test::ui::scripting_support::run_script(
        window, QStringLiteral("app.activeDocument.addTextLayer('Scripted', {font: 'Carlito', size: 40, x: 40, y: "
                               "60});")));
    const auto& document = std::as_const(MainWindowTestAccess::document(window));
    CHECK(layer_metadata(document, document.active_layer_id().value_or(patchy::LayerId{}),
                         patchy::kLayerMetadataTextFont) == kOther.toStdString());
    CHECK(stored_font() == mine);
  }
  MainWindow window;
  CHECK(TypeBar(window).shows(kPicked, QStringLiteral("Bold")));
  window.set_cli_automation_mode(true);
  CHECK(TypeBar(window).shows(patchy::ui::default_text_family(), QString()));
  CHECK(stored_font() == mine);
}

}  // namespace

std::vector<patchy::test::TestCase> type_font_memory_tests() {
  return {
      {"ui_type_font_restores_on_next_launch", ui_type_font_restores_on_next_launch},
      {"ui_type_font_memory_ignores_the_font_of_an_opened_file",
       ui_type_font_memory_ignores_the_font_of_an_opened_file},
      {"ui_type_font_memory_follows_new_text", ui_type_font_memory_follows_new_text},
      {"ui_type_font_memory_takes_picks_on_a_selected_layer", ui_type_font_memory_takes_picks_on_a_selected_layer},
      {"ui_type_font_falls_back_to_the_default_when_not_usable",
       ui_type_font_falls_back_to_the_default_when_not_usable},
      {"ui_type_font_with_a_chinese_name_restores", ui_type_font_with_a_chinese_name_restores},
      {"ui_type_font_memory_leaves_out_scripts_and_unattended_runs",
       ui_type_font_memory_leaves_out_scripts_and_unattended_runs},
  };
}
