// The Glyphs panel (GitHub issue 900, docs/glyphs-panel.md): the characters of a font, the search, putting a
// character into the text being edited, and the other forms of a selected one.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/letter_forms.hpp"
#include "ui/font_family_filters.hpp"
#include "ui/font_picker.hpp"
#include "ui/glyph_grid.hpp"
#include "ui/glyphs_panel.hpp"
#include "ui/image_document_io.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/panel_column.hpp"
#include "ui/text_layout.hpp"
#include "ui/unicode_characters.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSlider>
#include <QStatusBar>
#include <QTest>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolButton>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::GlyphCell;
using patchy::ui::GlyphGrid;
using patchy::ui::GlyphsPanel;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

const QString kPanelId = QStringLiteral("glyphsDock");
const QString kCarlito = QStringLiteral("Carlito");
const QString kMontserrat = QStringLiteral("Montserrat");
const QString kLargeFont = QStringLiteral("Noto Sans JP");
const QString kPrivateFont = QStringLiteral("Liberation Serif");  // has U+F004

// The bundled fonts these tests use, on every platform, and the panel's settings put aside.
std::list<SettingsValueRestorer> clean_glyph_settings() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file :
         {"montserrat/Montserrat-Regular.ttf", "montserrat/Montserrat-Bold.ttf", "carlito/Carlito-Regular.ttf",
          "carlito/Carlito-Bold.ttf", "noto_sans_jp/NotoSansJP-Regular.ttf", "liberation/LiberationSerif-Regular.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
  std::list<SettingsValueRestorer> restorers;
  auto settings = patchy::ui::app_settings();
  for (const auto& key : {QStringLiteral("glyphs/cellSize"), QStringLiteral("glyphs/recent"),
                          QStringLiteral("tools/textFontFamily"), QStringLiteral("tools/textFontStyle"),
                          QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey),
                          QString::fromLatin1(patchy::ui::kFontPickerStyleFilterKey),
                          QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey),
                          QString::fromLatin1(patchy::ui::kFontPickerFavoritesOnlyKey)}) {
    restorers.emplace_back(key);
    settings.remove(key);
  }
  settings.sync();
  return restorers;
}

QString text_of(char32_t code) { return QString::fromUcs4(&code, 1); }

// A column of a layer's stored run; the header line before the runs is not one.
std::string run_field(const patchy::Layer& layer, std::size_t run, int column) {
  const auto lines = QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataTextRuns)).split(QLatin1Char('\n'));
  return lines.value(static_cast<qsizetype>(run) + 1).split(QLatin1Char('\t')).value(column).toStdString();
}

// From the first column with ink to the last.
int ink_columns(const QImage& image) {
  int first = image.width();
  int last = -1;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      if (qAlpha(image.pixel(x, y)) > 40) {
        first = std::min(first, x);
        last = std::max(last, x);
      }
    }
  }
  return std::max(0, last - first + 1);
}

// A double-click's second half on a cell. QTest::mouseDClick on a widget sends no release, and Qt then
// counts the button as held in every later test: a text opened by a click there does not stay open.
void double_click_cell(const GlyphGrid& grid, int index) {
  const auto point = grid.cell_rect(index).center();
  QTest::mouseDClick(grid.viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QTest::mouseRelease(grid.viewport(), Qt::LeftButton, Qt::NoModifier, point);
  CHECK(QGuiApplication::mouseButtons() == Qt::NoButton);
}

struct Widgets {
  GlyphsPanel* panel{nullptr};
  patchy::ui::FontPickerCombo* font{nullptr};
  QComboBox* style{nullptr};
  QToolButton* follow{nullptr};
  QLineEdit* search{nullptr};
  QComboBox* show{nullptr};
  GlyphGrid* grid{nullptr};
  GlyphGrid* recent{nullptr};
  QLabel* details{nullptr};
  QLabel* hint{nullptr};
  QLabel* empty{nullptr};
  QSlider* size{nullptr};
  QPushButton* insert{nullptr};

  explicit Widgets(QWidget& owner) {
    panel = qobject_cast<GlyphsPanel*>(&owner);
    if (panel == nullptr) {
      panel = owner.findChild<GlyphsPanel*>(QStringLiteral("glyphsPanel"));
    }
    CHECK(panel != nullptr);
    find(font, "glyphsFontCombo");
    find(style, "glyphsStyleCombo");
    find(follow, "glyphsFollowTextButton");
    find(search, "glyphsSearchEdit");
    find(show, "glyphsShowCombo");
    find(grid, "glyphsGrid");
    find(recent, "glyphsRecentGrid");
    find(details, "glyphsDetailsLabel");
    find(hint, "glyphsHintLabel");
    find(empty, "glyphsEmptyLabel");
    find(size, "glyphsSizeSlider");
    find(insert, "glyphsInsertButton");
  }

  // The shown characters.
  [[nodiscard]] QString shown() const {
    QString out;
    for (const auto& cell : grid->cells()) {
      out += text_of(cell.code);
    }
    return out;
  }
  [[nodiscard]] int index_of(char32_t code, const GlyphGrid* in = nullptr) const {
    const auto& cells = (in != nullptr ? in : grid)->cells();
    const auto found = std::find_if(cells.begin(), cells.end(), [code](const GlyphCell& cell) { return cell.code == code; });
    return found == cells.end() ? -1 : static_cast<int>(found - cells.begin());
  }
  // A click the window system delivers, on the cell of `code`.
  void click(char32_t code, bool twice = false) const {
    const int index = index_of(code);
    CHECK(index >= 0);
    grid->set_current_index(index);
    grid->set_current_index(-1);
    const auto point = grid->cell_rect(index).center();
    CHECK(grid->viewport()->rect().contains(point));
    QTest::mouseClick(grid->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    if (twice) {
      double_click_cell(*grid, index);
    }
    QApplication::processEvents();
  }
  void choose_font(const QString& family) const {
    font->setCurrentFont(QFont(family));
    emit font->activated(font->currentIndex());
    QApplication::processEvents();
    CHECK(panel->family() == family);
  }

private:
  template <typename T>
  void find(T*& out, const char* name) {
    out = panel->findChild<T*>(QLatin1String(name));
    CHECK(out != nullptr);
  }
};

struct Scene {
  std::list<SettingsValueRestorer> restorers = clean_glyph_settings();
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};

  explicit Scene(const QString& text = QStringLiteral("Hello")) {
    show_window(window);
    window.resize(1280, 900);
    CHECK(run_script(window, QStringLiteral("const d = app.newDocument(720, 480, {name: 'Glyphs'});\n"
                                            "d.addTextLayer('%1', {font: 'Carlito', size: 60, x: 60, y: 120,"
                                            " color: '#1040c0'}).name = 'Title';")
                                 .arg(text)));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    require_action(window, "toolTypeAction")->trigger();
    settle();
    MainWindowTestAccess::mark_active_session_saved(window);
  }

  Widgets open_panel() {
    MainWindowTestAccess::show_panel(window, kPanelId);
    QApplication::processEvents();
    QApplication::processEvents();
    return Widgets(window);
  }
  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer(const char* name = "Title") {
    const auto* found = layer_named(std::as_const(document()), name);
    CHECK(found != nullptr);
    return *found;
  }
  [[nodiscard]] std::string stored(const char* key) { return layer().metadata().at(key); }
  [[nodiscard]] QTextEdit* editor() const { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); }
  void settle() {
    QApplication::processEvents();
    if (editor() != nullptr) {
      (void)wait_for_text_editor_settled(*canvas, 3000);
    }
    CHECK(process_events_until([this] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  }
  void open(int anchor, int position) {
    MainWindowTestAccess::edit_text_layer(window, layer().id());
    settle();
    CHECK(editor() != nullptr);
    select(anchor, position);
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
  // The family of the letter at `position`.
  [[nodiscard]] QString family_at(int position) const {
    QTextCursor cursor(editor()->document());
    cursor.setPosition(position);
    cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
    return cursor.charFormat().fontFamilies().toStringList().value(0);
  }
  void commit() {
    send_key_press(*editor(), Qt::Key_Return, Qt::ControlModifier);
    (void)wait_for_text_editor_closed(*canvas, 3000);
    settle();
    CHECK(editor() == nullptr);
  }
};

void ui_glyphs_panel_opens_from_the_window_menu() {
  Scene scene;
  auto* column = MainWindowTestAccess::panel_column(scene.window);
  CHECK(column != nullptr && column->has_panel(kPanelId));
  CHECK(!column->panel_visible(kPanelId));
  CHECK(column->section_order().back() == kPanelId);
  CHECK(!column->in_tab_group(kPanelId));
  const Widgets closed(scene.window);
  CHECK(closed.grid->cells().empty());  // no font is read for a closed panel

  auto* entry = require_action(scene.window, "windowPanelGlyphsAction");
  CHECK(entry->isCheckable() && !entry->isChecked());
  CHECK(entry->text().remove(QLatin1Char('&')) == QStringLiteral("Glyphs"));
  CHECK(entry->menuRole() == QAction::NoRole);
  CHECK(entry->shortcut().isEmpty());
  entry->trigger();
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(column->panel_visible(kPanelId) && column->panel_expanded(kPanelId) && entry->isChecked());
  CHECK(scene.window.findChild<QLabel*>(QStringLiteral("glyphsDockTitleLabel")) != nullptr);
  const Widgets panel(scene.window);
  CHECK(panel.panel->family() == kCarlito);
  CHECK(panel.grid->cells().size() == 2117 - 3);  // without U+0000, U+000D and U+FEFF

  CHECK(run_script(scene.window, QStringLiteral("patchy.ui.closePanel('glyphs');\n"
                                                "console.log('open=' + patchy.ui.panelState('glyphs').open);")));
  CHECK(backlog_contains(scene.window, QStringLiteral("open=false")));
  require_action(scene.window, "windowPanelGlyphsAction")->trigger();
  require_action(scene.window, "windowResetPanelsAction")->trigger();
  QApplication::processEvents();
  CHECK(!column->panel_visible(kPanelId));
}

// A layout saved before the panel existed (version 5) keeps every choice, the open Assets panel
// included, and the Glyphs panel joins closed at the end.
void ui_panel_layout_from_before_glyphs_panel_keeps_it_closed() {
  const auto font_settings = clean_glyph_settings();
  const QStringList keys = {QStringLiteral("window/panelLayoutVersion"), QStringLiteral("window/hiddenPanels"),
                            QStringLiteral("window/collapsedPanels"),    QStringLiteral("window/frontPanel"),
                            QStringLiteral("window/frontPanels"),        QStringLiteral("window/panelColumnWidth"),
                            QStringLiteral("window/panelSplitterState"), QStringLiteral("window/panelOrder"),
                            QStringLiteral("window/panelGroups")};
  std::list<SettingsValueRestorer> restorers;
  auto settings = patchy::ui::app_settings();
  for (const auto& key : keys) {
    restorers.emplace_back(key);
    settings.remove(key);
  }
  const QStringList order{QStringLiteral("assetsDock"), QStringLiteral("layersDock"), QStringLiteral("colorDock"),
                          QStringLiteral("infoDock"), QStringLiteral("propertiesDock"), QStringLiteral("historyDock")};
  settings.setValue(QStringLiteral("window/panelLayoutVersion"), 5);
  settings.setValue(QStringLiteral("window/hiddenPanels"), QStringList{QStringLiteral("infoDock")});
  settings.setValue(QStringLiteral("window/panelOrder"), order);
  settings.setValue(QStringLiteral("window/panelGroups"),
                    QStringList{QStringLiteral("layersDock,channelsDock,pathsDock"), QStringLiteral("colorDock,paletteDock")});
  settings.sync();
  {
    MainWindow window;
    auto* column = MainWindowTestAccess::panel_column(window);
    CHECK(column != nullptr);
    MainWindowTestAccess::read_panel_layout(window);
    show_window(window);
    CHECK(column->section_order() == (QStringList(order) << kPanelId));
    CHECK(column->panel_visible(QStringLiteral("assetsDock")));
    CHECK(!column->panel_visible(QStringLiteral("infoDock")));
    CHECK(!column->panel_visible(kPanelId));
    MainWindowTestAccess::show_panel(window, kPanelId);
    QApplication::processEvents();
    MainWindowTestAccess::write_panel_layout(window);
    CHECK(patchy::ui::app_settings().value(QStringLiteral("window/panelLayoutVersion")).toInt() == 6);
  }
  MainWindow window;
  MainWindowTestAccess::read_panel_layout(window);
  CHECK(MainWindowTestAccess::panel_column(window)->panel_visible(kPanelId));
}

// A double-click puts the character in at the caret in the panel's font. The session stays open, the
// keyboard is back in the text, and the next letter has the font of the letters around it.
void ui_glyphs_panel_inserts_at_the_caret() {
  Scene scene;
  const auto panel = scene.open_panel();
  scene.open(2, 2);
  QApplication::processEvents();
  CHECK(panel.hint->isHidden());
  panel.choose_font(kMontserrat);
  CHECK(!panel.follow->isChecked());
  panel.search->setText(QStringLiteral("U+2192"));
  CHECK(panel.shown() == text_of(0x2192));
  auto* editor = scene.editor();
  panel.click(0x2192, true);
  scene.settle();
  CHECK(scene.editor() == editor);
  CHECK(editor->toPlainText() == QStringLiteral("He") + text_of(0x2192) + QStringLiteral("llo"));
  CHECK(editor->textCursor().position() == 3 && !editor->textCursor().hasSelection());
  CHECK(editor->hasFocus());
  CHECK(scene.family_at(1) == kCarlito && scene.family_at(2) == kMontserrat && scene.family_at(3) == kCarlito);
  scene.type(QStringLiteral("xy"));
  CHECK(editor->toPlainText() == QStringLiteral("He") + text_of(0x2192) + QStringLiteral("xyllo"));
  CHECK(scene.family_at(3) == kCarlito && scene.family_at(4) == kCarlito);
  CHECK(panel.panel->family() == kMontserrat);  // the font picked in the panel stays
  // The recent row has it, in the font it was picked in.
  CHECK(panel.recent->cells().size() == 1 && panel.recent->cells().front().code == 0x2192);
  CHECK(panel.recent->cells().front().face->family == kMontserrat);

  // Undo takes the typed letters, then the character, and nothing else with it.
  MainWindowTestAccess::undo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("He") + text_of(0x2192) + QStringLiteral("llo"));
  MainWindowTestAccess::undo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("Hello"));
  MainWindowTestAccess::redo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("He") + text_of(0x2192) + QStringLiteral("llo"));
  scene.settle();
  scene.commit();
  CHECK(scene.stored(patchy::kLayerMetadataText) == (QStringLiteral("He") + text_of(0x2192) + QStringLiteral("llo")).toStdString());
  CHECK(scene.stored(patchy::kLayerMetadataTextRuns).find("Montserrat") != std::string::npos);
}

// Over a selection it takes the letters' place, in one Undo step of its own, and keeps their size and
// color. Enter in the grid inserts too and leaves the keyboard there.
void ui_glyphs_panel_replaces_the_selection() {
  Scene scene;
  const auto panel = scene.open_panel();
  scene.open(5, 5);
  scene.type(QStringLiteral("ab"));  // typed just before: not one step with the character
  auto* editor = scene.editor();
  scene.select(4, 1);  // backward
  panel.search->setText(QStringLiteral("copyright sign"));
  CHECK(panel.shown() == text_of(0xA9));
  panel.click(0xA9);
  CHECK(editor->textCursor().anchor() == 4 && editor->textCursor().position() == 1);  // a click alone changes nothing
  CHECK(scene.editor() == editor && editor->toPlainText() == QStringLiteral("Helloab"));
  CHECK(panel.grid->hasFocus() && panel.insert->isEnabled());
  const auto before = editor->textCursor().charFormat();
  QTest::keyClick(panel.grid, Qt::Key_Return);
  scene.settle();
  CHECK(editor->toPlainText() == QStringLiteral("H") + text_of(0xA9) + QStringLiteral("oab"));
  CHECK(panel.grid->hasFocus());
  CHECK(scene.family_at(1) == kCarlito);
  QTextCursor letter(editor->document());
  letter.setPosition(1);
  letter.setPosition(2, QTextCursor::KeepAnchor);
  CHECK(letter.charFormat().foreground() == before.foreground());
  CHECK(letter.charFormat().font().pixelSize() == before.font().pixelSize());
  QTest::keyClick(panel.grid, Qt::Key_Return);
  CHECK(editor->toPlainText() == QStringLiteral("H") + text_of(0xA9) + text_of(0xA9) + QStringLiteral("oab"));
  MainWindowTestAccess::undo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("H") + text_of(0xA9) + QStringLiteral("oab"));
  MainWindowTestAccess::undo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("Helloab"));
  MainWindowTestAccess::undo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("Hello"));
  // The Insert button does the same and gives the keyboard back.
  scene.select(0, 5);
  QTest::mouseClick(panel.insert, Qt::LeftButton);
  scene.settle();
  CHECK(editor->toPlainText() == text_of(0xA9));
  CHECK(editor->hasFocus());
  // All the text may go, and what is typed next still has its font, size and color.
  scene.type(QStringLiteral("z"));
  CHECK(editor->toPlainText() == text_of(0xA9) + QStringLiteral("z") && scene.family_at(1) == kCarlito);
}

// Every control of the panel can be used with a text open: nothing commits or changes it.
void ui_glyphs_panel_keeps_the_text_open() {
  Scene scene;
  const auto panel = scene.open_panel();
  scene.open(1, 3);
  auto* editor = scene.editor();
  const auto untouched = [&] {
    QApplication::processEvents();
    return scene.editor() == editor && editor->isVisible() && editor->toPlainText() == QStringLiteral("Hello") &&
           editor->textCursor().anchor() == 1 && editor->textCursor().position() == 3;
  };
  for (QWidget* widget : std::initializer_list<QWidget*>{panel.search, panel.show, panel.style, panel.size, panel.grid, panel.font}) {
    widget->setFocus(Qt::MouseFocusReason);
    CHECK(widget->hasFocus());
    CHECK(untouched());
  }
  // A press on what takes no keyboard: the buttons, a label, the space between. The text keeps it.
  auto* forms = panel.panel->findChild<QToolButton*>(QStringLiteral("glyphsFormsButton"));
  auto* characters = panel.panel->findChild<QToolButton*>(QStringLiteral("glyphsCharactersButton"));
  CHECK(forms != nullptr && characters != nullptr);
  for (QWidget* widget : std::initializer_list<QWidget*>{forms, characters, panel.follow, panel.follow, panel.insert, panel.details, panel.panel}) {
    editor->setFocus(Qt::OtherFocusReason);
    QTest::mouseClick(widget, Qt::LeftButton, Qt::NoModifier, widget == panel.panel ? QPoint(2, 2) : QPoint());
    CHECK(untouched());
    CHECK(process_events_until([editor] { return editor->hasFocus(); }, 2000));
  }
  CHECK(!panel.panel->shows_forms() && panel.follow->isChecked());
  panel.search->setFocus(Qt::MouseFocusReason);
  QTest::keyClicks(panel.search, QStringLiteral("arrow"));
  CHECK(panel.search->text() == QStringLiteral("arrow") && untouched());
  // Enter in the search goes to the found characters and inserts nothing.
  QTest::keyClick(panel.search, Qt::Key_Return);
  CHECK(panel.grid->hasFocus() && panel.grid->current_index() == 0 && untouched());
  // Escape in the grid, and in an empty search box, goes back to the text; in a filled one it clears.
  QTest::keyClick(panel.grid, Qt::Key_Escape);
  CHECK(editor->hasFocus() && untouched());
  panel.search->setFocus(Qt::MouseFocusReason);
  QTest::keyClick(panel.search, Qt::Key_Escape);
  CHECK(panel.search->text().isEmpty() && panel.search->hasFocus() && untouched());
  QTest::keyClick(panel.search, Qt::Key_Escape);
  CHECK(editor->hasFocus() && untouched());
  panel.choose_font(kMontserrat);  // the panel's font, not the text's
  CHECK(editor->hasFocus() && untouched() && scene.family_at(1) == kCarlito);
  // The lists are windows of their own.
  panel.show->setFocus(Qt::MouseFocusReason);
  panel.show->showPopup();
  QApplication::processEvents();
  CHECK(untouched());
  panel.show->hidePopup();
  CHECK(untouched());
  // A letter typed while the grid has the keyboard goes into the text, and is no tool shortcut.
  panel.grid->setFocus(Qt::MouseFocusReason);
  QTest::keyClick(panel.grid, Qt::Key_V, Qt::NoModifier);
  scene.settle();
  CHECK(scene.editor() == editor && editor->hasFocus());
  CHECK(editor->toPlainText() == QStringLiteral("Hvlo"));
}

// Without an open text nothing is inserted and nothing made, and the panel says what to do.
void ui_glyphs_panel_needs_an_open_text() {
  Scene scene;
  const auto panel = scene.open_panel();
  const auto layers = scene.document().layers().size();
  panel.search->setText(QStringLiteral("U+0041"));
  panel.click(U'A', true);
  QTest::keyClick(panel.grid, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(scene.editor() == nullptr);
  CHECK(scene.document().layers().size() == layers);
  CHECK(!MainWindowTestAccess::active_session_is_modified(scene.window));
  CHECK(panel.hint->isVisible() && panel.hint->text() == QStringLiteral("Edit a text to insert characters into it."));
  CHECK(!panel.insert->isEnabled());
  CHECK(scene.window.statusBar()->currentMessage() == QStringLiteral("Edit a text to insert characters into it."));
  CHECK(panel.recent->cells().empty());
  scene.open(0, 0);
  QApplication::processEvents();
  CHECK(panel.hint->isHidden() && panel.insert->isEnabled());
  scene.commit();
  CHECK(panel.hint->isVisible() && !panel.insert->isEnabled());
}

// The panel shows the font at the caret until another one is picked in it.
void ui_glyphs_panel_follows_the_text_font() {
  Scene scene;
  const auto panel = scene.open_panel();
  CHECK(panel.panel->family() == kCarlito && panel.follow->isChecked());
  scene.open(0, 5);
  auto* bar_font = scene.window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
  auto* bar_style = scene.window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(bar_font != nullptr && bar_style != nullptr);
  scene.select(3, 5);
  bar_font->setCurrentFont(QFont(kMontserrat));
  scene.settle();
  CHECK(panel.panel->family() == kMontserrat);
  bar_style->setCurrentIndex(bar_style->findData(QStringLiteral("Bold")));
  scene.settle();
  CHECK(panel.panel->style() == QStringLiteral("Bold"));
  CHECK(panel.style->currentData().toString() == QStringLiteral("Bold"));
  CHECK(panel.font->currentFont().family() == kMontserrat);
  scene.select(1, 1);
  CHECK(panel.panel->family() == kCarlito && panel.panel->style().isEmpty());
  // Picked in the panel: it stays, wherever the caret goes, until "Text Font" is on again.
  panel.choose_font(kPrivateFont);
  CHECK(!panel.follow->isChecked());
  scene.select(4, 4);
  CHECK(panel.panel->family() == kPrivateFont);
  QTest::mouseClick(panel.follow, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(panel.panel->family() == kMontserrat && panel.panel->style() == QStringLiteral("Bold"));
  CHECK(scene.editor() != nullptr && scene.editor()->toPlainText() == QStringLiteral("Hello"));
}

// By name, by code and by the character itself, in the whole font.
void ui_glyphs_panel_searches() {
  const auto restorers = clean_glyph_settings();
  GlyphsPanel owner;
  owner.resize(300, 560);
  owner.show();
  owner.set_text_font(kLargeFont, QString());
  const Widgets panel(owner);
  const auto found = [&panel](const QString& text) {
    panel.search->setText(text);
    return panel.shown();
  };
  const auto star = text_of(0x2605);
  CHECK(found(QStringLiteral("black star")) == star);
  CHECK(found(QStringLiteral("STAR bla")) == star);  // words in any order, each from its start
  CHECK(found(QStringLiteral("star")).contains(star) && found(QStringLiteral("star")).contains(text_of(0x2606)));
  CHECK(!found(QStringLiteral("star")).contains(QLatin1Char('A')));  // "start" never matches inside "capital letter A"
  for (const auto& code : {QStringLiteral("2605"), QStringLiteral("U+2605"), QStringLiteral("u+2605"), QStringLiteral("0x2605"),
                           QStringLiteral("\\u2605"), QStringLiteral(" 2605 "), star}) {
    CHECK(found(code) == star);
  }
  CHECK(found(QStringLiteral("A")) == QStringLiteral("A"));
  CHECK(found(QStringLiteral("\u6f22\u5b57")) == QStringLiteral("\u5b57\u6f22"));  // pasted text: its characters
  CHECK(found(QStringLiteral("1F100")) == text_of(0x1F100));
  CHECK(found(QStringLiteral("no such name")).isEmpty());
  CHECK(panel.empty->isVisible() && panel.grid->isHidden());
  // A search is over the whole font, whatever Show says; cleared, Show counts again.
  panel.search->clear();
  const int arrows = panel.show->findText(QStringLiteral("Arrows"));
  CHECK(arrows > 0);
  panel.show->setCurrentIndex(arrows);
  CHECK(panel.index_of(0x2192) >= 0 && panel.index_of(U'A') < 0 && panel.index_of(0x2605) < 0);
  CHECK(found(QStringLiteral("2605")) == star && !panel.show->isEnabled());
  panel.search->clear();
  CHECK(panel.index_of(0x2192) >= 0 && panel.index_of(U'A') < 0 && panel.show->isEnabled());
  const int block = panel.show->findText(QStringLiteral("Miscellaneous Symbols"));
  CHECK(block > arrows);
  panel.show->setCurrentIndex(block);
  CHECK(panel.index_of(0x2605) >= 0);
  CHECK(std::all_of(panel.grid->cells().begin(), panel.grid->cells().end(),
                    [](const GlyphCell& cell) { return cell.code >= 0x2600 && cell.code <= 0x26FF; }));
  // The code and name of the marked character.
  panel.grid->set_current_index(panel.index_of(0x2605));
  CHECK(panel.details->text() == QStringLiteral("U+2605 BLACK STAR"));
}

// A font of 16,732 characters: the grid draws the cells on show, keeps a bounded number of them, and
// reading and listing the font does not show as a stall.
void ui_glyphs_panel_draws_visible_cells_only() {
  const auto restorers = clean_glyph_settings();
  GlyphsPanel owner;
  owner.resize(300, 560);
  owner.show();
  owner.set_text_font(kLargeFont, QString());
  QApplication::processEvents();
  const Widgets panel(owner);
  CHECK(panel.grid->cells().size() > 16000);
  (void)owner.grab();
  const auto on_show = [&panel] {
    return panel.grid->columns() * (panel.grid->viewport()->height() / panel.grid->cell_side() + 2);
  };
  const int first = panel.grid->drawn_cells();
  CHECK(first > 0 && first <= on_show());
  (void)owner.grab();
  CHECK(panel.grid->drawn_cells() == first);  // from the cache
  auto* bar = panel.grid->verticalScrollBar();
  for (int step = 0; step <= 200; ++step) {
    bar->setValue(static_cast<int>(static_cast<qint64>(bar->maximum()) * step / 200));
    const int before = panel.grid->drawn_cells();
    (void)panel.grid->viewport()->grab();
    CHECK(panel.grid->drawn_cells() - before <= on_show());
  }
  CHECK(panel.grid->cached_cells() <= 2000);
}

// What a cell looks like: letters in the text color, a frame with a name for what cannot be seen, a
// ring under a combining mark.
void ui_glyphs_panel_cells_are_readable() {
  const auto restorers = clean_glyph_settings();
  GlyphsPanel owner;
  owner.resize(300, 560);
  owner.show();
  owner.set_text_font(kMontserrat, QString());
  const Widgets panel(owner);
  panel.size->setValue(panel.size->maximum());
  const auto ink_of = [&panel](char32_t code) {
    panel.search->setText(QStringLiteral("U+%1").arg(static_cast<uint>(code), 4, 16, QLatin1Char('0')));
    CHECK(panel.grid->cells().size() == 1);
    const auto image = panel.grid->viewport()->grab(panel.grid->cell_rect(0)).toImage().convertToFormat(QImage::Format_RGB32);
    const auto background = image.pixel(0, 0);
    QRect ink;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (image.pixel(x, y) != background) {
          ink |= QRect(x, y, 1, 1);
        }
      }
    }
    return ink;
  };
  const int side = panel.grid->cell_side();
  const QRect cell(0, 0, side, side);
  const auto letter = ink_of(U'H');
  CHECK(!letter.isEmpty() && cell.adjusted(2, 2, -2, -2).contains(letter));
  CHECK(std::abs(letter.center().x() - side / 2) <= 2);
  const auto space = ink_of(0xA0);  // NO-BREAK SPACE: its short name in a frame
  CHECK(space.width() > side * 3 / 4 && space.height() > side * 3 / 4);
  const auto mark = ink_of(0x0301);  // COMBINING ACUTE ACCENT over its ring
  CHECK(mark.height() > side / 3);
  CHECK(panel.details->text().contains(QStringLiteral("COMBINING ACUTE ACCENT")) || panel.grid->current_index() < 0);
  save_widget_artifact("issue_900_cells_mark", owner);
  // The size is kept for the next panel.
  CHECK(patchy::ui::app_settings().value(QStringLiteral("glyphs/cellSize")).toInt() == side);
  const GlyphsPanel next;
  CHECK(next.grid()->cell_side() == side);
}

// Above U+FFFF and private use: in, undone, redone, stored, and the same after a PSD save.
void ui_glyphs_panel_inserts_characters_of_every_plane() {
  Scene scene;
  const auto panel = scene.open_panel();
  scene.open(5, 5);
  auto* editor = scene.editor();
  panel.choose_font(kLargeFont);
  panel.search->setText(QStringLiteral("U+1F100"));
  panel.click(0x1F100, true);
  scene.settle();
  const auto wide = QStringLiteral("Hello") + text_of(0x1F100);
  CHECK(editor->toPlainText() == wide && editor->textCursor().position() == 7);
  MainWindowTestAccess::undo(scene.window);
  CHECK(editor->toPlainText() == QStringLiteral("Hello"));
  MainWindowTestAccess::redo(scene.window);
  CHECK(editor->toPlainText() == wide);
  scene.select(7, 7);
  panel.choose_font(kPrivateFont);
  panel.search->setText(QStringLiteral("F004"));
  CHECK(panel.details->text().startsWith(QStringLiteral("1 ")));
  panel.click(0xF004, true);
  CHECK(panel.details->text().startsWith(QStringLiteral("U+F004 ")));
  scene.settle();
  const auto both = wide + text_of(0xF004);
  CHECK(editor->toPlainText() == both);
  CHECK(scene.family_at(7) == kPrivateFont);
  scene.commit();
  CHECK(scene.stored(patchy::kLayerMetadataText) == both.toStdString());
  const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(scene.document()));
  const auto* saved = layer_named(reopened, "Title");
  CHECK(saved != nullptr);
  CHECK(saved->metadata().at(patchy::kLayerMetadataText) == both.toStdString());
  for (const int column : {0, 1, 6}) {  // where each run starts, its length and its font
    for (std::size_t run = 0; run < 3U; ++run) {
      CHECK(run_field(*saved, run, column) == run_field(scene.layer(), run, column));
    }
  }
  CHECK(run_field(*saved, 1, 6) == "Noto%20Sans%20JP" && run_field(*saved, 2, 6) == "Liberation%20Serif");
  // The recent characters come back in the next window, the last one first.
  GlyphsPanel next;
  next.show();
  QApplication::processEvents();
  CHECK(next.recent_grid()->cells().size() == 2);
  CHECK(next.recent_grid()->cells()[0].code == 0xF004 && next.recent_grid()->cells()[1].code == 0x1F100);
}

// At the column's narrowest the controls fit beside each other and nothing widens the column.
void ui_glyphs_panel_fits_the_narrow_column() {
  Scene scene;
  auto* column = MainWindowTestAccess::panel_column(scene.window);
  const int floor = column->minimumSizeHint().width();
  const auto panel = scene.open_panel();
  CHECK(column->minimumSizeHint().width() == floor);
  const LanguageRestorer language;
  for (const auto* code : {"en", "ja", "de"}) {
    CHECK(patchy::ui::LocalizationManager::instance().set_language(QString::fromLatin1(code), false));
    // The texts change first, then the layout makes room for them.
    CHECK(process_events_until([&panel] { return panel.follow->width() >= panel.follow->minimumSizeHint().width(); }, 3000));
    CHECK(panel.panel->minimumSizeHint().width() <= column->width());
    for (const QWidget* widget : std::initializer_list<const QWidget*>{panel.font, panel.style, panel.follow, panel.search, panel.show,
                                                                       panel.grid, panel.size, panel.insert}) {
      CHECK(panel.panel->rect().contains(QRect(widget->mapTo(panel.panel, QPoint(0, 0)), widget->size())));
      const int needed = widget->minimumWidth() > 0 ? widget->minimumWidth() : widget->minimumSizeHint().width();
      if (widget->width() < needed) {
        std::printf("  %s %s: %d of %d, panel %d\n", code, qPrintable(widget->objectName()), widget->width(), needed,
                    panel.panel->width());
      }
      CHECK(widget->width() >= needed);
    }
    CHECK(panel.grid->columns() >= 3);
  }
}

void ui_unicode_character_names_and_codes() {
  using patchy::ui::unicode_character_name;
  CHECK(unicode_character_name(U'A') == QStringLiteral("LATIN CAPITAL LETTER A"));
  CHECK(unicode_character_name(0x1F600) == QStringLiteral("GRINNING FACE"));
  CHECK(unicode_character_name(0xAC01) == QStringLiteral("HANGUL SYLLABLE GAG"));
  CHECK(unicode_character_name(0x4E00) == QStringLiteral("CJK UNIFIED IDEOGRAPH-4E00"));
  CHECK(unicode_character_name(0xE000).isEmpty() && unicode_character_name(0x378).isEmpty());
  CHECK(patchy::ui::unicode_character_short_name(0xA0) == QStringLiteral("NBSP"));
  CHECK(patchy::ui::unicode_block_of(0x2605)->name == QStringLiteral("Miscellaneous Symbols"));
  CHECK(patchy::ui::character_code_text(0x41) == QStringLiteral("U+0041"));
  CHECK(patchy::ui::character_code_text(0x1F600) == QStringLiteral("U+1F600"));
  patchy::ui::TypedCharacterCode typed;
  CHECK(patchy::ui::parse_character_code(QStringLiteral("U+1f600"), typed) && typed.code == 0x1F600 && typed.only_code);
  CHECK(patchy::ui::parse_character_code(QStringLiteral("face"), typed) && typed.code == 0xFACE && !typed.only_code);
  CHECK(!patchy::ui::parse_character_code(QStringLiteral("U+110000"), typed));
  CHECK(!patchy::ui::parse_character_code(QStringLiteral("U+D800"), typed));
  CHECK(!patchy::ui::parse_character_code(QStringLiteral("star"), typed));
  const auto hearts = patchy::ui::unicode_characters_named(QStringLiteral("heart suit"));
  CHECK(std::find(hearts.begin(), hearts.end(), char32_t{0x2665}) != hearts.end());
  CHECK(std::is_sorted(hearts.begin(), hearts.end()));
}

// The glyph column 16 of the stored runs names for the letter at `position`, as it is written there.
std::string stored_form(const patchy::Layer& layer, int position) {
  const auto runs = QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataTextRuns));
  for (const auto& line : runs.split(QLatin1Char('\n'))) {
    const auto fields = line.split(QLatin1Char('\t'));
    if (fields.size() >= 17 && fields[0].toInt() <= position && position < fields[0].toInt() + fields[1].toInt()) {
      return fields[16].toStdString();
    }
  }
  return "-";
}

// Two pictures of text: how many pixels differ in columns [from, to).
int changed_pixels(const QImage& first, const QImage& second, int from, int to) {
  int changed = 0;
  for (int y = 0; y < std::min(first.height(), second.height()); ++y) {
    for (int x = from; x < std::min({first.width(), second.width(), to}); ++x) {
      changed += first.pixel(x, y) != second.pixel(x, y) ? 1 : 0;
    }
  }
  return changed;
}

// Two pictures of a document, leaving out what only the edges of the letters differ by.
int strongly_changed_pixels(const QImage& first, const QImage& second) {
  int changed = 0;
  for (int y = 0; y < std::min(first.height(), second.height()); ++y) {
    for (int x = 0; x < std::min(first.width(), second.width()); ++x) {
      changed += std::abs(qGray(first.pixel(x, y)) - qGray(second.pixel(x, y))) > 80 ? 1 : 0;
    }
  }
  return changed;
}

// The forms of one letter come from its font, each really drawn by the feature named for it, by glyph
// number (fontTools on the same file: Carlito's g is glyph 93, with 94 and 150).
void ui_letter_forms_come_from_the_font() {
  const auto restorers = clean_glyph_settings();
  const auto face = patchy::ui::glyph_face(kCarlito, QString());
  CHECK(face != nullptr);
  const auto g = patchy::ui::letter_forms(*face, U'g');
  CHECK(g.ordinary == 93U);
  CHECK(g.others.size() == 2U);
  if (g.others.size() == 2U) {
    CHECK(g.others[0] == (patchy::psd::PsdPickedGlyph{94, "salt", 1}));
    CHECK(g.others[1] == (patchy::psd::PsdPickedGlyph{150, "ordn", 1}));
  }
  const auto one = patchy::ui::letter_forms(*face, U'1');
  std::vector<int> glyphs;
  for (const auto& form : one.others) {
    glyphs.push_back(form.glyph);
  }
  CHECK(one.ordinary == 400U && (glyphs == std::vector<int>{382, 392, 408, 423, 1148, 1281}));
  CHECK(patchy::ui::letter_forms(*face, U'&').others.empty());
  CHECK(patchy::ui::letter_forms(*face, char32_t{0x3042}).ordinary == 0U);  // not in the font

  patchy::ui::SelectedLetter letter{U'g', kCarlito, QString(), std::nullopt, 0U};
  CHECK(patchy::ui::selected_letter_glyph(*face, letter) == 93U);
  letter.stylistic_sets = 8U;  // ss04
  CHECK(patchy::ui::selected_letter_glyph(*face, letter) == 94U);
  letter.picked = patchy::psd::PsdPickedGlyph{150, "sups", 1};
  CHECK(patchy::ui::selected_letter_glyph(*face, letter) == 150U);
}

// The second view lists the forms of the one character selected in the text and gives it the picked one:
// that letter alone, in one Undo step, with the text and the selection as they were.
void ui_glyphs_panel_gives_a_letter_another_form() {
  Scene scene(QStringLiteral("eggs 1"));
  const auto panel = scene.open_panel();
  auto* forms = panel.panel->findChild<QToolButton*>(QStringLiteral("glyphsFormsButton"));
  auto* characters = panel.panel->findChild<QToolButton*>(QStringLiteral("glyphsCharactersButton"));
  CHECK(forms != nullptr && characters != nullptr && characters->isChecked());
  QTest::mouseClick(forms, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(panel.panel->shows_forms() && panel.grid->isHidden() && !panel.empty->text().isEmpty());
  for (const QWidget* hidden : std::initializer_list<const QWidget*>{panel.font, panel.style, panel.search, panel.show}) {
    CHECK(hidden->isHidden());
  }
  scene.open(0, 0);
  CHECK(panel.grid->isHidden());  // nothing selected
  scene.select(1, 3);
  CHECK(panel.grid->isHidden());  // two letters
  scene.select(1, 2);
  auto* editor = scene.editor();
  CHECK(!panel.grid->isHidden() && panel.empty->isHidden());
  const auto glyphs = [&panel] {
    std::vector<quint32> out;
    for (const auto& cell : panel.grid->cells()) {
      out.push_back(cell.glyph);
    }
    return out;
  };
  CHECK((glyphs() == std::vector<quint32>{93, 94, 150}));
  CHECK(panel.grid->current_index() == 0);  // the form in use
  save_widget_artifact("ui_glyphs_panel_other_forms", *panel.panel);
  const auto pick = [&panel](int index) {
    double_click_cell(*panel.grid, index);
  };
  pick(1);
  scene.settle();
  CHECK(scene.editor() == editor && editor->hasFocus() && editor->toPlainText() == QStringLiteral("eggs 1"));
  CHECK(editor->textCursor().anchor() == 1 && editor->textCursor().position() == 2);
  CHECK(panel.grid->current_index() == 1 && (glyphs() == std::vector<quint32>{93, 94, 150}));
  // The letter after it is as it was, and so is a letter typed beside the picked one.
  scene.select(2, 3);
  CHECK(panel.grid->current_index() == 0);
  scene.select(2, 2);
  scene.type(QStringLiteral("g"));
  CHECK(editor->toPlainText() == QStringLiteral("egggs 1"));
  scene.select(2, 3);
  CHECK(panel.grid->current_index() == 0);
  scene.select(1, 2);
  CHECK(panel.grid->current_index() == 1);
  MainWindowTestAccess::undo(scene.window);  // the typed letter
  CHECK(editor->toPlainText() == QStringLiteral("eggs 1"));
  MainWindowTestAccess::undo(scene.window);  // the form
  scene.settle();
  scene.select(1, 2);
  CHECK(panel.grid->current_index() == 0);
  MainWindowTestAccess::redo(scene.window);
  scene.settle();
  scene.select(1, 2);
  CHECK(panel.grid->current_index() == 1);
  scene.commit();
  CHECK(panel.grid->isHidden());
  CHECK(scene.stored(patchy::kLayerMetadataText) == "eggs 1");
  CHECK(stored_form(scene.layer(), 1) == "glyph:94:salt:1");
  CHECK(stored_form(scene.layer(), 0) == "-" && stored_form(scene.layer(), 2) == "-");

  // Edited again, it is still there; the first cell is the way back.
  scene.open(1, 2);
  CHECK(panel.grid->current_index() == 1);
  QTest::keyClick(panel.grid, Qt::Key_Home);
  QTest::keyClick(panel.grid, Qt::Key_Return);
  scene.settle();
  CHECK(panel.grid->current_index() == 0);
  scene.commit();
  CHECK(scene.stored(patchy::kLayerMetadataTextRuns).find("glyph:") == std::string::npos);

  QTest::mouseClick(characters, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(!panel.panel->shows_forms() && !panel.grid->isHidden() && !panel.search->isHidden());
  CHECK(panel.grid->cells().size() > 1000U);
}

// The picked form is what the layer, a saved PSD and its reopened text draw, and another font takes it off.
void ui_glyphs_panel_form_is_drawn_and_kept() {
  Scene scene(QStringLiteral("g1"));
  const auto plain = patchy::ui::qimage_from_pixel_buffer(scene.layer().pixels());
  const auto panel = scene.open_panel();
  panel.panel->show_forms(true);
  scene.open(0, 1);
  CHECK(panel.grid->cells().size() == 3U);
  double_click_cell(*panel.grid, 1);
  scene.settle();
  scene.select(1, 2);
  CHECK(panel.grid->cells().size() == 7U);
  double_click_cell(*panel.grid, 5);  // sups
  scene.settle();
  scene.commit();
  CHECK(stored_form(scene.layer(), 0) == "glyph:94:salt:1" && stored_form(scene.layer(), 1) == "glyph:1148:sups:1");
  const auto picked = patchy::ui::qimage_from_pixel_buffer(scene.layer().pixels());
  save_image_artifact("ui_glyphs_panel_form_plain", plain);
  save_image_artifact("ui_glyphs_panel_form_picked", picked);
  CHECK(changed_pixels(plain, picked, 0, plain.width()) > 200);

  // The superscript figure is narrower and the layout gives it its own width.
  CHECK(ink_columns(picked) + 5 < ink_columns(plain));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(scene.document());
  const auto reopened = patchy::psd::DocumentIo::read(bytes);
  const auto* twin = layer_named(reopened, "Title");
  CHECK(twin != nullptr);
  if (twin != nullptr) {
    CHECK(stored_form(*twin, 0) == "glyph:94:salt:1" && stored_form(*twin, 1) == "glyph:1148:sups:1");
  }
  // Rendered anew from what was stored, it is the same picture.
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.findLayer('Title').rerenderText();")));
  scene.settle();
  CHECK(patchy::ui::qimage_from_pixel_buffer(scene.layer().pixels()) == picked);

  // Convert to Shape takes the outlines of the same glyphs.
  const auto as_text = patchy::ui::qimage_from_document(scene.document(), false);
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.findLayer('Title').convertToShape();")));
  scene.settle();
  CHECK(!patchy::layer_is_text(scene.layer()));
  const auto as_shape = patchy::ui::qimage_from_document(scene.document(), false);
  CHECK(strongly_changed_pixels(as_text, as_shape) < 10);
  MainWindowTestAccess::undo(scene.window);
  scene.settle();
  CHECK(patchy::layer_is_text(scene.layer()) && stored_form(scene.layer(), 0) == "glyph:94:salt:1");

  // In another font the glyph would be another one.
  scene.open(0, 2);
  auto* family = scene.window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  CHECK(family != nullptr);
  family->setCurrentFont(QFont(kMontserrat));
  scene.settle();
  CHECK(scene.editor()->toPlainText() == QStringLiteral("g1"));
  scene.commit();
  CHECK(scene.stored(patchy::kLayerMetadataTextRuns).find("glyph:") == std::string::npos);
}

// The same in a column and for a raised letter: the picked glyph is drawn whole, in the letter's place.
void ui_glyphs_panel_form_in_columns_and_raised_letters() {
  Scene scene(QStringLiteral("x"));
  const auto panel = scene.open_panel();
  panel.panel->show_forms(true);
  const auto with_form = [&](const char* orientation, double raised) {
    CHECK(run_script(scene.window, QStringLiteral("const d = app.activeDocument;\nd.findLayer('Title').remove();\n"
                                                  "d.addTextLayer('go', {font: 'Carlito', size: 90, x: 200, y: 120,"
                                                  " color: '#1040c0', orientation: '%1'}).name = 'Title';")
                                      .arg(QLatin1String(orientation))));
    scene.settle();
    const auto before = patchy::ui::qimage_from_document(scene.document(), false);
    scene.open(0, 1);
    if (raised != 0.0) {
      QTextCharFormat shifted;
      shifted.setProperty(patchy::ui::kTextBaselineShiftFormatProperty, raised);
      scene.editor()->textCursor().mergeCharFormat(shifted);
      scene.settle();
    }
    CHECK(panel.grid->cells().size() == 3U);
    double_click_cell(*panel.grid, 1);
    scene.settle();
    scene.commit();
    CHECK(stored_form(scene.layer(), 0) == "glyph:94:salt:1" && stored_form(scene.layer(), 1) == "-");
    const auto after = patchy::ui::qimage_from_document(scene.document(), false);
    CHECK(strongly_changed_pixels(before, after) > 100);
    // The layer's outlines, which know no edge to be cut at, are where the layer's pixels are.
    CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.findLayer('Title').convertToShape();")));
    scene.settle();
    const auto shape = patchy::ui::qimage_from_document(scene.document(), false);
    CHECK(strongly_changed_pixels(after, shape) < 10);
    return after;
  };
  save_image_artifact("ui_glyphs_panel_form_vertical", with_form("vertical", 0.0));
  save_image_artifact("ui_glyphs_panel_form_raised", with_form("horizontal", 40.0));
}

}  // namespace

std::vector<patchy::test::TestCase> glyphs_panel_tests() {
  return {
      {"ui_unicode_character_names_and_codes", ui_unicode_character_names_and_codes},
      {"ui_glyphs_panel_opens_from_the_window_menu", ui_glyphs_panel_opens_from_the_window_menu},
      {"ui_panel_layout_from_before_glyphs_panel_keeps_it_closed", ui_panel_layout_from_before_glyphs_panel_keeps_it_closed},
      {"ui_glyphs_panel_inserts_at_the_caret", ui_glyphs_panel_inserts_at_the_caret},
      {"ui_glyphs_panel_replaces_the_selection", ui_glyphs_panel_replaces_the_selection},
      {"ui_glyphs_panel_keeps_the_text_open", ui_glyphs_panel_keeps_the_text_open},
      {"ui_glyphs_panel_needs_an_open_text", ui_glyphs_panel_needs_an_open_text},
      {"ui_glyphs_panel_follows_the_text_font", ui_glyphs_panel_follows_the_text_font},
      {"ui_glyphs_panel_searches", ui_glyphs_panel_searches},
      {"ui_glyphs_panel_draws_visible_cells_only", ui_glyphs_panel_draws_visible_cells_only},
      {"ui_glyphs_panel_cells_are_readable", ui_glyphs_panel_cells_are_readable},
      {"ui_glyphs_panel_inserts_characters_of_every_plane", ui_glyphs_panel_inserts_characters_of_every_plane},
      {"ui_glyphs_panel_fits_the_narrow_column", ui_glyphs_panel_fits_the_narrow_column},
      {"ui_letter_forms_come_from_the_font", ui_letter_forms_come_from_the_font},
      {"ui_glyphs_panel_gives_a_letter_another_form", ui_glyphs_panel_gives_a_letter_another_form},
      {"ui_glyphs_panel_form_is_drawn_and_kept", ui_glyphs_panel_form_is_drawn_and_kept},
      {"ui_glyphs_panel_form_in_columns_and_raised_letters", ui_glyphs_panel_form_in_columns_and_raised_letters},
  };
}
