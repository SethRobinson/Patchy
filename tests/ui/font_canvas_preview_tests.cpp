// The options bar's open font and style lists show the entry under the pointer, or the one the
// arrow keys reach, on the text a pick would change (GitHub issue 887; docs/font-canvas-preview.md).
// Three rules run through every test: what the canvas shows is what the pick gives, a list closed
// without a pick puts the frame back exactly, and until a pick nothing that is stored changes
// (layers, history, the changed mark, the open session, Recent fonts, the remembered font).
#include "color/color_management.hpp"
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pattern_resource.hpp"
#include "core/pixel_buffer.hpp"
#include "core/pixel_depth.hpp"
#include "core/text_warp.hpp"
#include "ocr/ocr_fake_engine.hpp"
#include "ocr_test_support.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/font_family_filters.hpp"
#include "ui/font_picker.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/missing_fonts_dialog.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDialog>
#include <QDir>
#include <QFontDatabase>
#include <QImage>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTest>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolButton>
#include <QVariant>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using patchy::test::ui::process_events_until;
using patchy::test::ui::require_action;
using patchy::test::ui::require_canvas;
using patchy::test::ui::send_key;
using patchy::test::ui::send_mouse;
using patchy::test::ui::SettingsValueRestorer;
using patchy::test::ui::show_window;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

// Families that ship in the source tree with a Regular and a Bold face, and one display face.
const QString kBase = QStringLiteral("Carlito");
const QString kPicked = QStringLiteral("Montserrat");
const QString kDisplay = QStringLiteral("Lobster");
const QString kMissing = QStringLiteral("Patchy Uninstalled Family");
// Preferences > Tools, "Preview fonts and styles on the canvas".
const QString kCanvasPreviewKey = QStringLiteral("view/previewFontsOnCanvas");

std::list<SettingsValueRestorer> clean_font_settings() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file : {"montserrat/Montserrat-Regular.ttf", "montserrat/Montserrat-Bold.ttf",
                             "carlito/Carlito-Regular.ttf", "carlito/Carlito-Bold.ttf",
                             "lobster/Lobster-Regular.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
  std::list<SettingsValueRestorer> restorers;
  auto settings = patchy::ui::app_settings();
  for (const auto& key :
       {QStringLiteral("tools/textFontFamily"), QStringLiteral("tools/textFontStyle"),
        QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey),
        QString::fromLatin1(patchy::ui::kFontPickerStyleFilterKey),
        QString::fromLatin1(patchy::ui::kFontPickerLanguageFilterKey),
        QString::fromLatin1(patchy::ui::kFontPickerFavoritesOnlyKey), kCanvasPreviewKey}) {
    restorers.emplace_back(key);
    settings.remove(key);
  }
  settings.sync();
  return restorers;
}

// Everything a hover must leave alone.
struct Stored {
  struct LayerState {
    std::map<std::string, std::string> metadata;
    std::vector<std::uint8_t> pixels;
    int x{0};
    int y{0};
    int width{0};
    int height{0};
    std::uint64_t content_revision{0};
    std::uint64_t render_revision{0};
    bool operator==(const LayerState&) const = default;
  };
  std::vector<LayerState> layers;
  std::size_t undo_depth{0};
  bool modified{false};
  QVariant remembered_family;
  QVariant remembered_style;
  QVariant recent_families;
  QString bar_family;
  QString bar_style;
  bool editor_open{false};
  QString editor_html;
  int editor_revision{0};
  int selection_anchor{0};
  int selection_position{0};
  bool operator==(const Stored&) const = default;
};

struct OpenFontList {
  QWidget* popup{nullptr};
  QLineEdit* search{nullptr};
  QListView* list{nullptr};
};

// The pixels that differ, and by how much at most.
struct Difference {
  std::int64_t pixels{0};
  int largest{0};
};

Difference difference(const QImage& left, const QImage& right) {
  Difference out;
  if (left.size() != right.size()) {
    return {std::int64_t{1} << 40, 255};
  }
  const auto a = left.convertToFormat(QImage::Format_RGBA8888);
  const auto b = right.convertToFormat(QImage::Format_RGBA8888);
  for (int y = 0; y < a.height(); ++y) {
    const auto* first = a.constScanLine(y);
    const auto* second = b.constScanLine(y);
    for (int x = 0; x < a.width(); ++x) {
      int largest = 0;
      for (int channel = 0; channel < 4; ++channel) {
        largest = std::max(largest, std::abs(first[x * 4 + channel] - second[x * 4 + channel]));
      }
      out.pixels += largest > 0 ? 1 : 0;
      out.largest = std::max(out.largest, largest);
    }
  }
  return out;
}

struct Scene {
  std::list<SettingsValueRestorer> restorers = clean_font_settings();
  MainWindow window;
  CanvasWidget* canvas{nullptr};
  patchy::ui::FontPickerCombo* fonts{nullptr};
  QComboBox* styles{nullptr};

  // `script` makes the document; its last text layer ends up selected, saved and at 100%.
  explicit Scene(const QString& script) {
    show_window(window);
    // An earlier test can leave the pointer where the list opens, and the list's sample follows it.
    QCursor::setPos(window.geometry().topLeft() - QPoint(40, 40));
    CHECK(run_script(window, script));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    fonts = window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
    styles = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
    CHECK(fonts != nullptr && styles != nullptr);
    use_tool("toolTypeAction");
    settle();
    MainWindowTestAccess::mark_active_session_saved(window);
  }

  void use_tool(const char* action) {
    require_action(window, action)->trigger();
    QApplication::processEvents();
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }

  [[nodiscard]] const patchy::Layer& layer(const char* name) {
    const auto* found = patchy::test::ui::scripting_support::layer_named(std::as_const(document()), name);
    CHECK(found != nullptr);
    return *found;
  }

  [[nodiscard]] QTextEdit* editor() const {
    return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  }

  // The list's preview is on the canvas, or gone from it, and the canvas shows the document.
  void settle() {
    CHECK(process_events_until(
        [this] { return !MainWindowTestAccess::text_list_preview_pending(window) && canvas->render_settled(); },
        20000));
    QApplication::processEvents();
  }

  [[nodiscard]] QImage frame() {
    settle();
    return canvas->grab().toImage();
  }

  [[nodiscard]] Stored stored() {
    Stored out;
    const auto& layers = std::as_const(document()).layers();
    for (const auto& item : layers) {
      const auto& pixels = std::as_const(item).pixels();
      const auto bytes = pixels.data();
      Stored::LayerState state;
      state.metadata = std::map<std::string, std::string>(item.metadata().begin(), item.metadata().end());
      state.pixels.assign(bytes.begin(), bytes.end());
      const auto bounds = item.bounds();
      state.x = bounds.x;
      state.y = bounds.y;
      state.width = bounds.width;
      state.height = bounds.height;
      state.content_revision = item.content_revision();
      state.render_revision = item.render_revision();
      out.layers.push_back(std::move(state));
    }
    out.undo_depth = MainWindowTestAccess::active_session_undo_depth(window);
    out.modified = MainWindowTestAccess::active_session_is_modified(window);
    const auto settings = patchy::ui::app_settings();
    out.remembered_family = settings.value(QStringLiteral("tools/textFontFamily"));
    out.remembered_style = settings.value(QStringLiteral("tools/textFontStyle"));
    out.recent_families = settings.value(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
    out.bar_family = fonts->currentFont().family();
    out.bar_style = styles->currentData().toString();
    if (const auto* open = editor(); open != nullptr) {
      out.editor_open = true;
      out.editor_html = open->toHtml();
      out.editor_revision = open->document()->revision();
      out.selection_anchor = open->textCursor().anchor();
      out.selection_position = open->textCursor().position();
    }
    return out;
  }

  void select(const std::vector<const char*>& names) {
    std::vector<patchy::LayerId> ids;
    for (const auto* name : names) {
      ids.push_back(layer(name).id());
    }
    MainWindowTestAccess::select_layers(window, ids, ids.back());
    QApplication::processEvents();
  }

  [[nodiscard]] OpenFontList open_fonts() {
    fonts->showPopup();
    QApplication::processEvents();
    return visible_fonts();
  }

  [[nodiscard]] static OpenFontList visible_fonts() {
    OpenFontList out;
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() == QString::fromLatin1(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
        out.popup = widget;
      }
    }
    CHECK(out.popup != nullptr);
    out.search = out.popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
    out.list = out.popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
    CHECK(out.search != nullptr && out.list != nullptr);
    return out;
  }

  // A click gives the combo the keyboard before its list opens; from the editor straight to the
  // list the focus change would end an open session.
  void open_styles() {
    styles->setFocus(Qt::MouseFocusReason);
    styles->showPopup();
    QApplication::processEvents();
    CHECK(styles->view()->isVisible());
  }
};

QModelIndex font_row(const OpenFontList& fonts, const QString& family) {
  const auto* model = fonts.list->model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row, 0);
    // A family picked before has a second row, in Recent, which this list keeps hidden.
    if (!fonts.list->isRowHidden(row) && index.data(Qt::DisplayRole).toString() == family &&
        index.data(patchy::ui::kFontPickerRowKindRole).toInt() ==
            static_cast<int>(patchy::ui::FontPickerRowKind::family)) {
      return index;
    }
  }
  CHECK(false);
  return {};
}

QPoint last_mouse_position;  // on the screen, of the latest move_mouse

void move_mouse(QWidget& viewport, QPoint position) {
  last_mouse_position = viewport.mapToGlobal(position);
  send_mouse(viewport, QEvent::MouseMove, position, Qt::NoButton, Qt::NoButton);
}

QPoint row_point(QAbstractItemView& view, const QModelIndex& index) {
  const auto rect = view.visualRect(index);
  return {rect.left() + 12, rect.center().y()};
}

// Returns the place in the list's viewport the pointer went to. Two centred rows of a long list
// are at the same place, and a pointer that did not move points at nothing: it goes one pixel
// further then, as a real one has to move to reach another row.
QPoint point_at_font(const OpenFontList& fonts, const QString& family) {
  const auto index = font_row(fonts, family);
  fonts.list->scrollTo(index, QAbstractItemView::PositionAtCenter);
  QApplication::processEvents();
  auto* viewport = fonts.list->viewport();
  auto position = row_point(*fonts.list, index);
  if (viewport->mapToGlobal(position) == last_mouse_position) {
    position.rx() += 1;
  }
  move_mouse(*viewport, position);
  return position;
}

void click_font(const OpenFontList& fonts, const QString& family) {
  const auto index = font_row(fonts, family);
  const auto position = row_point(*fonts.list, index);
  auto* viewport = fonts.list->viewport();
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, position);
  QApplication::processEvents();
}

QModelIndex style_row(QComboBox& styles, const QString& face) {
  // The family's default style can carry no name of its own (macOS): its row shows it.
  const int named = styles.findData(face);
  const int row = named >= 0 ? named : styles.findText(face);
  for (int index = 0; row < 0 && index < styles.count(); ++index) {
    std::cout << "  style row " << index << ": " << styles.itemText(index).toStdString() << " / "
              << styles.itemData(index).toString().toStdString() << '\n';
  }
  CHECK(row >= 0);
  return styles.model()->index(row, styles.modelColumn());
}

void point_at_style(QComboBox& styles, const QString& face) {
  const auto index = style_row(styles, face);
  styles.view()->scrollTo(index);
  move_mouse(*styles.view()->viewport(), row_point(*styles.view(), index));
}

// A key in the style list's open popup as a real press arrives (canvas_view_tools_tests.cpp).
void press_in_style_list(QComboBox& styles, int key) {
  QKeyEvent shortcut(QEvent::ShortcutOverride, key, Qt::NoModifier);
  shortcut.ignore();
  QApplication::sendEvent(styles.view(), &shortcut);
  if (styles.view()->isVisible()) {
    send_key(*styles.view(), key);
  }
  QApplication::processEvents();
}

QTextEdit* open_session(Scene& scene, const char* name) {
  MainWindowTestAccess::edit_text_layer(scene.window, scene.layer(name).id());
  (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
  auto* editor = scene.editor();
  CHECK(editor != nullptr);
  return editor;
}

QString text_document(const QString& layers, const QString& after = QString()) {
  return QStringLiteral("const d = app.newDocument(640, 360, {name: 'Fonts'});\n") + layers + QStringLiteral("\n") + after;
}

const QString kPlainText = QStringLiteral(
    "d.addTextLayer('Word art', {font: 'Carlito', size: 72, x: 60, y: 80, color: '#1040c0'}).name = 'Words';");

// How far a color may be off (of 255) when a check that found a difference is made again. The
// offscreen platform draws a face at a size it has just loaded with slightly different edges (up to
// 12), with or without a preview; late in a long run it loads the same face again and again.
// Whatever is really wrong is wrong the second time too, and a letter that moved by any part of a
// pixel differs by far more. An outline, a bevel and a glow built on such an edge enlarge it.
constexpr int kFreshFaceEdge = 16;
constexpr int kFreshFaceEdgeWithEffects = 112;

// One round of check_font_and_style, which leaves the document as it was. `agree` turns false when
// the font shown again is off by more than `fresh`, or the picked one by more than `tolerance` too.
QImage font_and_style_round(Scene& scene, const char* what, int tolerance, int fresh, bool& agree) {
  const auto report = [what](const char* step, const Difference& found) {
    if (found.largest > 0) {
      std::cout << "  " << what << ", " << step << ": " << found.pixels << " pixels differ, by up to "
                << found.largest << '\n';
    }
  };
  const auto before = scene.stored();
  const auto original = scene.frame();
  QImage font_shown;
  for (const bool style : {false, true}) {
    const auto step_before = scene.stored();
    const auto step_original = scene.frame();
    const auto open_and_point = [&] {
      if (style) {
        scene.open_styles();
        CHECK(difference(scene.frame(), step_original).pixels == 0);
        point_at_style(*scene.styles, QStringLiteral("Bold"));
      } else {
        const auto fonts = scene.open_fonts();
        CHECK(difference(scene.frame(), step_original).pixels == 0);
        point_at_font(fonts, kPicked);
      }
      const auto shown = scene.frame();
      if (!scene.canvas->document_preview_shown()) {
        std::cout << "  " << what << ": nothing shown from the " << (style ? "style" : "font") << " list\n";
      }
      CHECK(scene.canvas->document_preview_shown());
      CHECK(difference(shown, step_original).pixels > 100);
      CHECK((scene.stored() == step_before));
      return shown;
    };
    const auto shown = open_and_point();
    if (style) {
      press_in_style_list(*scene.styles, Qt::Key_Escape);
      CHECK(!scene.styles->view()->isVisible());
    } else {
      font_shown = shown;
      QTest::keyClick(Scene::visible_fonts().search, Qt::Key_Escape);
    }
    const auto cancelled = difference(scene.frame(), step_original);
    report(style ? "style cancelled" : "font cancelled", cancelled);
    CHECK(cancelled.pixels == 0);
    CHECK(!scene.canvas->document_preview_shown());
    CHECK((scene.stored() == step_before));

    const auto shown_again = open_and_point();
    const auto repeated = difference(shown_again, shown);
    report(style ? "style shown again" : "font shown again", repeated);
    agree = agree && repeated.largest <= fresh;
    if (style) {
      press_in_style_list(*scene.styles, Qt::Key_Return);
      CHECK(!scene.styles->view()->isVisible());
    } else {
      click_font(Scene::visible_fonts(), kPicked);
    }
    const auto picked = scene.frame();
    CHECK(!scene.canvas->document_preview_shown());
    const auto found = difference(picked, shown);
    report(style ? "style picked" : "font picked", found);
    agree = agree && found.largest <= std::max(tolerance, fresh);
    CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == step_before.undo_depth + 1U);
    CHECK(MainWindowTestAccess::active_session_is_modified(scene.window));
  }
  MainWindowTestAccess::undo(scene.window);
  MainWindowTestAccess::undo(scene.window);
  CHECK(difference(scene.frame(), original).pixels == 0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth);
  return font_shown;
}

// Hovers a font and a style, closes without a pick, then picks each: see the file comment. Returns
// the frame with the font on show.
QImage check_font_and_style(Scene& scene, const char* what, int tolerance = 0, int fresh = kFreshFaceEdge) {
  bool agree = true;
  auto shown = font_and_style_round(scene, what, tolerance, 0, agree);
  if (!agree) {
    agree = true;
    shown = font_and_style_round(scene, what, tolerance, fresh, agree);
  }
  CHECK(agree);
  return shown;
}

void ui_font_list_shows_the_pointed_font_on_the_canvas() {
  Scene scene(text_document(kPlainText));
  const auto shown = check_font_and_style(scene, "point text");
  patchy::test::ui::save_image_artifact("ui_font_list_canvas_preview", shown);
}

// The arrow keys, Page keys and Enter: a step shows its font, and Enter keeps the font on show.
void ui_font_list_preview_follows_the_keyboard() {
  Scene scene(text_document(kPlainText));
  const auto original = scene.frame();
  const auto before = scene.stored();
  auto fonts = scene.open_fonts();
  const auto current = fonts.list->currentIndex().data(Qt::DisplayRole).toString();
  CHECK(current == kBase);
  QTest::keyClick(fonts.search, Qt::Key_Down);
  const auto stepped = fonts.list->currentIndex().data(Qt::DisplayRole).toString();
  CHECK(stepped != kBase);
  scene.settle();
  CHECK(scene.canvas->document_preview_shown());
  CHECK((scene.stored() == before));
  // Back on the current font: the text as it is.
  QTest::keyClick(fonts.search, Qt::Key_Up);
  CHECK(difference(scene.frame(), original).pixels == 0);
  CHECK(!scene.canvas->document_preview_shown());

  // The pointer chose another font than the row the keys are on: Enter takes what is on show.
  point_at_font(fonts, kDisplay);
  const auto shown = scene.frame();
  QTest::keyClick(fonts.search, Qt::Key_Return);
  CHECK(difference(scene.frame(), shown).pixels == 0);
  CHECK(scene.fonts->currentFont().family() == kDisplay);
  CHECK(scene.layer("Words").metadata().at(patchy::kLayerMetadataTextFont) == kDisplay.toStdString());
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth + 1U);
}

void ui_style_list_preview_follows_the_keyboard() {
  Scene scene(text_document(kPlainText));
  const auto original = scene.frame();
  const auto before = scene.stored();
  scene.open_styles();
  CHECK(!scene.canvas->document_preview_shown());
  while (scene.styles->view()->currentIndex().row() + 1 < scene.styles->count() &&
         scene.styles->view()->currentIndex() != style_row(*scene.styles, QStringLiteral("Bold"))) {
    press_in_style_list(*scene.styles, Qt::Key_Down);
  }
  const auto shown = scene.frame();
  CHECK(scene.canvas->document_preview_shown());
  CHECK(difference(shown, original).pixels > 100);
  CHECK((scene.stored() == before));
  press_in_style_list(*scene.styles, Qt::Key_Return);
  CHECK(difference(scene.frame(), shown).pixels == 0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth + 1U);
}

// What does not point at a font changes nothing on the canvas, and what changes the list under the
// pointer goes back to the text as it is.
void ui_font_list_preview_ignores_what_the_user_did_not_point_at() {
  Scene scene(text_document(kPlainText));
  const auto original = scene.frame();
  auto fonts = scene.open_fonts();
  auto* viewport = fonts.list->viewport();
  // The list opening under a still pointer sends a move at the place the pointer already is.
  const auto position = point_at_font(fonts, kDisplay);
  const auto shown = scene.frame();
  CHECK(difference(shown, original).pixels > 100);

  // The wheel moves another row under the still pointer.
  auto* bar = fonts.list->verticalScrollBar();
  const int scrolled = bar->value();
  bar->setValue(scrolled > bar->minimum() ? scrolled - fonts.list->visualRect(font_row(fonts, kDisplay)).height()
                                          : scrolled + fonts.list->visualRect(font_row(fonts, kDisplay)).height());
  QApplication::processEvents();
  if (bar->value() != scrolled) {
    CHECK(fonts.list->indexAt(position).data(Qt::DisplayRole).toString() != kDisplay);
    move_mouse(*viewport, position);
    CHECK(difference(scene.frame(), shown).pixels == 0);
  }

  // A header row, and leaving the list.
  const auto* model = fonts.list->model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row, 0);
    if (index.data(patchy::ui::kFontPickerRowKindRole).toInt() !=
        static_cast<int>(patchy::ui::FontPickerRowKind::family)) {
      fonts.list->scrollTo(index);
      QApplication::processEvents();
      move_mouse(*viewport, row_point(*fonts.list, index));
      break;
    }
  }
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(viewport, &leave);
  CHECK(difference(scene.frame(), shown).pixels == 0);

  // The star of the row: the font stays on show and the click picks nothing.
  const auto starred = font_row(fonts, kDisplay);
  fonts.list->scrollTo(starred);
  QApplication::processEvents();
  const auto star = patchy::ui::font_picker_row_button_rect(fonts.list->visualRect(starred),
                                                            patchy::ui::FontPickerRowButton::favorite, false)
                        .center();
  move_mouse(*viewport, star);
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, star);
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier,
                    patchy::ui::font_picker_row_button_rect(fonts.list->visualRect(font_row(fonts, kDisplay)),
                                                            patchy::ui::FontPickerRowButton::favorite, false)
                        .center());
  CHECK(fonts.popup->isVisible());
  CHECK(difference(scene.frame(), shown).pixels == 0);

  // Typing a search moves the current row by itself: nothing is pointed at any more.
  fonts.search->setText(QStringLiteral("Mont"));
  CHECK(difference(scene.frame(), original).pixels == 0);
  CHECK(!scene.canvas->document_preview_shown());
  // Enter then picks the row the search is on, as ever.
  QTest::keyClick(fonts.search, Qt::Key_Return);
  scene.settle();
  CHECK(scene.fonts->currentFont().family() == kPicked);

  // A filter does the same.
  fonts = scene.open_fonts();
  point_at_font(fonts, kDisplay);
  scene.settle();
  CHECK(scene.canvas->document_preview_shown());
  auto* favorites = fonts.popup->findChild<QToolButton*>(QStringLiteral("textFontPickerFavoritesButton"));
  CHECK(favorites != nullptr);
  favorites->toggle();
  scene.settle();
  CHECK(!scene.canvas->document_preview_shown());
  favorites->toggle();
  fonts.popup->close();
  scene.settle();
}

// The text open in the editor: only the selected letters change, and the session keeps its
// letters, formats, selection and own history.
void ui_font_list_previews_the_selection_of_an_open_session() {
  Scene scene(text_document(kPlainText));
  auto* editor = open_session(scene, "Words");
  auto cursor = editor->textCursor();
  cursor.setPosition(0);
  cursor.setPosition(4, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  scene.settle();
  const auto before = scene.stored();
  CHECK(before.editor_open);

  auto fonts = scene.open_fonts();
  // On the current font: the list is open and the session's highlight still shows.
  point_at_font(fonts, kBase);
  const auto listed = scene.frame();
  point_at_font(fonts, kPicked);
  const auto shown = scene.frame();
  CHECK(scene.canvas->document_preview_shown());
  CHECK(difference(shown, listed).pixels > 100);
  CHECK((scene.stored() == before));
  point_at_font(fonts, kBase);
  CHECK(difference(scene.frame(), listed).pixels == 0);
  point_at_font(fonts, kPicked);
  scene.settle();
  QTest::keyClick(fonts.search, Qt::Key_Escape);
  scene.settle();
  CHECK(!scene.canvas->document_preview_shown());
  CHECK((scene.stored() == before));
  fonts = scene.open_fonts();
  point_at_font(fonts, kBase);
  CHECK(difference(scene.frame(), listed).pixels == 0);

  // The pick changes those letters and no others.
  point_at_font(fonts, kPicked);
  CHECK(difference(scene.frame(), shown).pixels == 0);
  click_font(fonts, kPicked);
  scene.settle();
  CHECK(!scene.canvas->document_preview_shown());
  const auto family_at = [editor](int position) {
    auto at = editor->textCursor();
    at.setPosition(position);
    return at.charFormat().fontFamilies().toStringList().value(0);
  };
  CHECK(family_at(1) == kPicked && family_at(4) == kPicked);
  CHECK(family_at(6) == kBase);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth);

  // The same letters in the style list; the letters drawn are the ones the pick gives.
  scene.open_styles();
  point_at_style(*scene.styles, QStringLiteral("Bold"));
  scene.settle();
  CHECK(scene.canvas->document_preview_shown());
  press_in_style_list(*scene.styles, Qt::Key_Return);
  scene.settle();
  CHECK(!scene.canvas->document_preview_shown());
  CHECK(scene.editor() == editor);
  patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
  (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth + 1U);
}

// With nothing selected in the session a pick sets all of its text.
void ui_font_list_previews_a_whole_open_session() {
  Scene scene(text_document(kPlainText));
  auto* editor = open_session(scene, "Words");
  auto cursor = editor->textCursor();
  cursor.clearSelection();
  editor->setTextCursor(cursor);
  scene.settle();
  const auto before = scene.stored();
  auto fonts = scene.open_fonts();
  point_at_font(fonts, kPicked);
  const auto shown = scene.frame();
  CHECK((scene.stored() == before));
  click_font(fonts, kPicked);
  scene.settle();
  patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
  (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);
  CHECK(scene.layer("Words").metadata().at(patchy::kLayerMetadataTextFont) == kPicked.toStdString());
  // The letters, clear of the lines and handles of the session's box.
  const auto bounds = scene.layer("Words").bounds();
  const QRect letters(
      scene.canvas->widget_position_for_document_point(QPoint(bounds.x, bounds.y)) + QPoint(6, 14),
      scene.canvas->widget_position_for_document_point(QPoint(bounds.x + bounds.width, bounds.y + bounds.height)) -
          QPoint(0, 14));
  CHECK(letters.width() > 100);
  CHECK(difference(scene.frame().copy(letters), shown.copy(letters)).pixels == 0);
}

// Several selected text layers change together, as the pick does, in one undo step. A hidden or
// locked layer among them behaves as it does for the pick.
void ui_font_list_previews_every_selected_text_layer() {
  const auto script = text_document(QStringLiteral(
      "d.addTextLayer('First line', {font: 'Carlito', size: 48, x: 40, y: 30, color: '#a02020'}).name = 'First';\n"
      "d.addTextLayer('Second line', {font: 'Carlito', size: 48, x: 40, y: 120, color: '#206020'}).name = 'Second';\n"
      "d.addTextLayer('Not chosen', {font: 'Carlito', size: 48, x: 40, y: 210, color: '#202020'}).name = 'Third';\n"
      "d.addTextLayer('Hidden', {font: 'Carlito', size: 48, x: 340, y: 210}).name = 'Hidden';\n"
      "d.layers.find(l => l.name === 'Hidden').visible = false;"));
  Scene scene(script);
  scene.select({"First", "Second", "Hidden"});
  MainWindowTestAccess::mark_active_session_saved(scene.window);
  const auto original = scene.frame();
  const auto shown = check_font_and_style(scene, "three layers");
  // Both chosen layers changed; the third text did not.
  const auto part = [&](const QImage& image, int top, int height) {
    const auto corner = scene.canvas->widget_position_for_document_point(QPoint(20, top));
    return image.copy(QRect(corner, QSize(560, height)));
  };
  CHECK(difference(part(shown, 20, 70), part(original, 20, 70)).pixels > 100);
  CHECK(difference(part(shown, 110, 70), part(original, 110, 70)).pixels > 100);
  CHECK(difference(part(shown, 200, 80), part(original, 200, 80)).pixels == 0);
}

// Several faces, sizes and colors in one layer: the hover keeps what the pick keeps, and closing
// the list brings every run back.
void ui_font_list_preview_keeps_mixed_formatting() {
  const auto script = text_document(QStringLiteral(
      "d.addTextLayer([{text: 'Big ', size: 72, color: '#c02020'}, {text: 'bold ', bold: true, size: 40},"
      " {text: 'lobster ', font: 'Lobster', size: 56, color: '#2040c0'}, {text: 'end', size: 30}],"
      " {font: 'Carlito', size: 48, x: 30, y: 90, color: '#202020'}).name = 'Mixed';"));
  {
    // The offscreen platform draws a face at a size it has just loaded with slightly different
    // edges, with or without a preview: the first use happens here.
    Scene first_use(script);
    first_use.fonts->setCurrentFont(QFont(kPicked));
    emit first_use.fonts->activated(first_use.fonts->currentIndex());
    first_use.settle();
    first_use.open_styles();
    press_in_style_list(*first_use.styles, Qt::Key_Escape);
    first_use.styles->setCurrentIndex(first_use.styles->findData(QStringLiteral("Bold")));
    emit first_use.styles->activated(first_use.styles->currentIndex());
    first_use.settle();
  }
  Scene scene(script);
  const auto runs = scene.layer("Mixed").metadata().at(patchy::kLayerMetadataTextRuns);
  (void)check_font_and_style(scene, "mixed text");
  CHECK(scene.layer("Mixed").metadata().at(patchy::kLayerMetadataTextRuns) == runs);
}

// Every way text is laid out, and the other pixel formats.
void ui_font_list_preview_matches_the_pick_for_every_kind_of_text() {
  struct Kind {
    const char* name;
    QString layers;
    QString after;
    int tolerance{0};
    // Start, length and baseline shift of each run, in 40 px letters.
    std::vector<std::array<int, 3>> shifts{};
  };
  const std::vector<Kind> kinds = {
      {"box text",
       QStringLiteral("d.addTextLayer('Text that wraps in its own box', {font: 'Carlito', size: 40, x: 60, y: 60,"
                      " box: {width: 300, height: 200}, align: 'center'}).name = 'Words';"),
       {}},
      // "ug" stands over the box's top edge, "cg" hangs under its line.
      {"box text with a baseline shift",
       QStringLiteral("d.addTextLayer('Dug\\nScg end', {font: 'Carlito', size: 40, x: 60, y: 110,"
                      " box: {width: 300, height: 200}}).name = 'Words';"),
       {},
       0,
       {{0, 1, 0}, {1, 3, 60}, {4, 1, 0}, {5, 2, -45}, {7, 4, 0}}},
      {"vertical text",
       QStringLiteral("d.addTextLayer('Down', {font: 'Carlito', size: 48, x: 300, y: 40,"
                      " orientation: 'vertical'}).name = 'Words';"),
       {}},
      // "ug" stands right of the first column, "cg" left of the second.
      {"vertical text with a baseline shift",
       QStringLiteral("d.addTextLayer('Dug\\nScg end', {font: 'Carlito', size: 40, x: 300, y: 30,"
                      " orientation: 'vertical'}).name = 'Words';"),
       {},
       0,
       {{0, 1, 0}, {1, 3, 60}, {4, 1, 0}, {5, 2, -45}, {7, 4, 0}}},
      {"area text",
       QStringLiteral("d.addTextLayer('Letters inside a wide triangle go in many lines here', {font: 'Carlito',"
                      " size: 28, area: {subpaths: [{closed: true, anchors: [{x: 320, y: 20}, {x: 600, y: 330},"
                      " {x: 40, y: 330}]}]}}).name = 'Words';"),
       {}},
      {"text on a path",
       QStringLiteral("d.addTextLayer('Along a bent line', {font: 'Carlito', size: 44,"
                      " path: {subpaths: [{closed: false, anchors: [{x: 40, y: 240}, {x: 300, y: 120},"
                      " {x: 600, y: 240}]}]}}).name = 'Words';"),
       {}},
      {"turned text", kPlainText,
       QStringLiteral("d.layers.find(l => l.name === 'Words').transform({matrix: [0.9, 0.35, -0.35, 0.9, 90, -20]});")},
      {"16-bit", kPlainText, QStringLiteral("d.convertBitDepth(16);")},
      {"32-bit", kPlainText, QStringLiteral("d.convertBitDepth(32);")},
  };
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  for (const auto& kind : kinds) {
    Scene scene(text_document(kind.layers, kind.after));
    scene.select({"Words"});
    if (!kind.shifts.empty()) {
      auto runs = QStringLiteral("v8");
      for (const auto& [start, length, shift] : kind.shifts) {
        runs += QStringLiteral("\n%1\t%2\t40\t0\t0\t#1040c0\tCarlito\tauto\t0\t1\t1\t0\t\t0\t0\t%3")
                    .arg(start)
                    .arg(length)
                    .arg(shift);
      }
      scene.document().find_layer(scene.layer("Words").id())->metadata()[patchy::kLayerMetadataTextRuns] =
          runs.toStdString();
      CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
      scene.settle();
    }
    MainWindowTestAccess::mark_active_session_saved(scene.window);
    std::cout << "  " << kind.name << '\n';
    (void)check_font_and_style(scene, kind.name, kind.tolerance);
  }
}

void add_effects(Scene& scene, const char* name) {
  auto* layer = scene.document().find_layer(scene.layer(name).id());
  CHECK(layer != nullptr);
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.distance = 12.0F;
  shadow.size = 14.0F;
  layer->layer_style().drop_shadows.push_back(shadow);
  patchy::LayerOuterGlow glow;
  glow.enabled = true;
  glow.size = 18.0F;
  layer->layer_style().outer_glows.push_back(glow);
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.size = 5.0F;
  stroke.color = {255, 200, 0};
  layer->layer_style().strokes.push_back(stroke);
  patchy::LayerBevelEmboss bevel;
  bevel.enabled = true;
  bevel.size = 6.0F;
  layer->layer_style().bevels.push_back(bevel);
  MainWindowTestAccess::refresh_layer_ui(scene.window);
  scene.canvas->document_changed();
  scene.settle();
  MainWindowTestAccess::mark_active_session_saved(scene.window);
}

// Effects reach past the letters: the area that changes includes them.
void ui_font_list_preview_matches_the_pick_with_layer_effects() {
  Scene scene(text_document(kPlainText));
  add_effects(scene, "Words");
  const auto shown = check_font_and_style(scene, "effects", 0, kFreshFaceEdgeWithEffects);
  patchy::test::ui::save_image_artifact("ui_font_list_canvas_preview_effects", shown);
}

void ui_font_list_preview_matches_the_pick_on_warped_text() {
  Scene scene(text_document(kPlainText));
  patchy::TextWarp warp;
  warp.style = "warpArc";
  warp.value = 40.0;
  auto* layer = scene.document().find_layer(scene.layer("Words").id());
  CHECK(layer != nullptr);
  CHECK(MainWindowTestAccess::apply_text_warp(scene.window, *layer, warp));
  MainWindowTestAccess::refresh_layer_ui(scene.window);
  scene.canvas->document_changed();
  MainWindowTestAccess::mark_active_session_saved(scene.window);
  (void)check_font_and_style(scene, "warped text");
}

void ui_font_list_preview_matches_the_pick_in_a_palette_document() {
  Scene scene(text_document(kPlainText));
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors = {{255, 255, 255}, {16, 64, 192}, {0, 0, 0}, {120, 140, 220}};
  editing.palette_revision = 1;
  scene.document().palette_editing() = editing;
  scene.canvas->document_changed();
  MainWindowTestAccess::mark_active_session_saved(scene.window);
  (void)check_font_and_style(scene, "palette mode");
}

// CMYK Proof shows the frame, and so the preview, through the working CMYK profile.
void ui_font_list_preview_matches_the_pick_in_cmyk_proof() {
  if (!patchy::working_cmyk_space()->has_profile()) {
    std::cout << "[SKIP] no working CMYK profile\n";
    return;
  }
  Scene scene(text_document(kPlainText));
  scene.select({"Words"});
  const auto rgb = scene.frame();
  require_action(scene.window, "imageModeCmykProofAction")->trigger();
  CHECK(difference(scene.frame(), rgb).pixels > 100);
  (void)check_font_and_style(scene, "CMYK proof");
}

// Zoomed out the frame is drawn from a smaller copy; the preview goes through the same one.
void ui_font_list_preview_matches_the_pick_zoomed_out_and_turned() {
  struct View {
    const char* name;
    double zoom;
    double angle;
  };
  for (const auto& view : {View{"40%", 0.4, 0.0}, View{"170%", 1.7, 0.0}, View{"turned view", 1.0, 30.0}}) {
    Scene scene(text_document(kPlainText));
    scene.canvas->set_zoom(view.zoom);
    scene.canvas->set_view_rotation(view.angle);
    std::cout << "  " << view.name << '\n';
    (void)check_font_and_style(scene, view.name, 3);
  }
}

// One run of a story: start, length, size, baseline shift, tracking and leading (0: automatic).
struct StoryRun {
  int start{0};
  int length{0};
  double size{40.0};
  double shift{0.0};
  int tracking{0};
  double leading{0.0};
  QString family{kBase};
};

// Gives the layer "Words" these runs and draws it again, as a file with them would open.
void set_story_runs(Scene& scene, const std::vector<StoryRun>& runs) {
  auto text = QStringLiteral("v8");
  for (const auto& run : runs) {
    text += QStringLiteral("\n%1\t%2\t%3\t0\t0\t#1040c0\t%4\t%5\t%6\t1\t1\t0\t\t0\t0\t%7")
                .arg(run.start)
                .arg(run.length)
                .arg(run.size)
                .arg(run.family)
                .arg(run.leading > 0.0 ? QString::number(run.leading) : QStringLiteral("auto"))
                .arg(run.tracking)
                .arg(run.shift);
  }
  scene.select({"Words"});
  auto& metadata = scene.document().find_layer(scene.layer("Words").id())->metadata();
  metadata[patchy::kLayerMetadataTextRuns] = text.toStdString();
  if (std::any_of(runs.begin(), runs.end(), [](const StoryRun& run) { return run.leading > 0.0; })) {
    // The Character panel gives a layer with a leading of its own this layout too.
    metadata[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
  }
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
  scene.settle();
  MainWindowTestAccess::mark_active_session_saved(scene.window);
}

// A title the way the reported one is set: large first letters, the others smaller and raised by their line.
const std::vector<StoryRun> kTitleRuns = {{0, 1, 78.0, 0.0},  {1, 7, 60.0, 26.0}, {8, 2, 60.0, 0.0},
                                          {10, 1, 78.0, 42.0}, {11, 5, 60.0, 72.0}};
const QString kTitleBox = QStringLiteral(
    "d.addTextLayer('Dungeon\\n  Scroll', {font: 'Carlito', size: 60, x: 80, y: 70, color: '#1040c0',"
    " box: {width: 420, height: 250}}).name = 'Words';");
const QString kTitlePoint = QStringLiteral(
    "d.addTextLayer('Dungeon\\n  Scroll', {font: 'Carlito', size: 60, x: 80, y: 110, color: '#1040c0'}).name = 'Words';");

QImage page_of(const patchy::Document& document) {
  return patchy::ui::qimage_from_document(document, true).convertToFormat(QImage::Format_RGBA8888);
}

struct StageCase {
  std::string name;
  QString layers{kPlainText};
  QString after{};
  std::vector<StoryRun> runs{};
  std::function<void(Scene&)> prepare{};
  // The letters selected in an open session (none: a caret), or no session at all.
  std::optional<std::pair<int, int>> selection{};
  bool session{false};
  double zoom{1.0};
  double angle{0.0};
  // A warped layer is edited flat, so a session shows other pixels than the layer has.
  bool edited_flat{false};
  // How far a color may be off once the file is read back: the place of turned text is worked out
  // again from the numbers in the file, which moves the edge of a letter by a rounding step.
  int reopened_tolerance{0};
  // How far a color may be off on the second try.
  int repeat_allowance{kFreshFaceEdge};
};

// The same entry in four places: on show under the pointer, picked, applied to the layer, and read
// back from the saved file, drawn there again by an edit that changes nothing. All four pictures are
// of the whole document, without the session's box, caret and highlight. Returns what differs by more
// than `allowance` (of 255).
std::vector<std::string> stage_differences(const StageCase& stage, bool style, int allowance) {
  std::vector<std::string> wrong;
  const auto compare = [&](const char* what, const QImage& left, const QImage& right, int tolerance = 0) {
    const auto found = difference(left, right);
    if (found.largest <= std::max(tolerance, allowance)) {
      return;
    }
    auto text = stage.name + (style ? " [style] " : " [font] ") + what + ": " + std::to_string(found.pixels) +
                " pixels differ, by up to " + std::to_string(found.largest);
    wrong.push_back(text);
    const auto file = QString::fromStdString("stage_" + stage.name + (style ? "_style_" : "_font_") + what)
                          .replace(QLatin1Char(' '), QLatin1Char('_'));
    patchy::test::ui::save_image_artifact(file.toStdString() + "_a", left);
    patchy::test::ui::save_image_artifact(file.toStdString() + "_b", right);
  };
  Scene scene(text_document(stage.layers, stage.after));
  scene.select({"Words"});
  if (!stage.runs.empty()) {
    set_story_runs(scene, stage.runs);
  }
  if (stage.prepare) {
    stage.prepare(scene);
    MainWindowTestAccess::refresh_layer_ui(scene.window);
    scene.canvas->document_changed();
    scene.settle();
  }
  scene.canvas->set_zoom(stage.zoom);
  scene.canvas->set_view_rotation(stage.angle);
  scene.settle();
  MainWindowTestAccess::mark_active_session_saved(scene.window);
  const auto original = page_of(std::as_const(scene.document()));
  QTextEdit* editor = nullptr;
  if (stage.session) {
    editor = open_session(scene, "Words");
    auto cursor = editor->textCursor();
    cursor.setPosition(stage.selection.has_value() ? stage.selection->first : 0);
    if (stage.selection.has_value()) {
      cursor.setPosition(stage.selection->second, QTextCursor::KeepAnchor);
    }
    editor->setTextCursor(cursor);
    (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
    scene.settle();
    if (!stage.edited_flat) {
      compare("session opened", page_of(std::as_const(scene.document())), original);
    }
  }
  const auto stored = scene.stored();
  const auto listed = page_of(std::as_const(scene.document()));
  const auto point = [&](const QString& entry) {
    if (style) {
      point_at_style(*scene.styles, entry);
    } else {
      point_at_font(Scene::visible_fonts(), entry);
    }
    scene.settle();
  };
  const auto open = [&] {
    if (style) {
      scene.open_styles();
    } else {
      (void)scene.open_fonts();
    }
  };
  const auto entry = style ? QStringLiteral("Bold") : kPicked;
  open();
  // Two fonts under the pointer first, then Esc: nothing of them may stay.
  point(style ? QStringLiteral("Regular") : kDisplay);
  point(entry);
  if (!scene.canvas->document_preview_shown()) {
    wrong.push_back(stage.name + (style ? " [style]" : " [font]") + " shows nothing");
  }
  const auto hovered = page_of(scene.canvas->previewed_document());
  if (style) {
    press_in_style_list(*scene.styles, Qt::Key_Escape);
  } else {
    QTest::keyClick(Scene::visible_fonts().search, Qt::Key_Escape);
  }
  scene.settle();
  compare("cancelled", page_of(std::as_const(scene.document())), listed);
  if (!(scene.stored() == stored)) {
    wrong.push_back(stage.name + " a cancelled list left something behind");
  }
  open();
  point(entry);
  compare("hovered again", page_of(scene.canvas->previewed_document()), hovered);
  if (style) {
    press_in_style_list(*scene.styles, Qt::Key_Return);
  } else {
    click_font(Scene::visible_fonts(), entry);
  }
  scene.settle();
  if (editor != nullptr) {
    (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
    scene.settle();
  }
  const auto picked = page_of(std::as_const(scene.document()));
  compare("hovered and picked", hovered, picked);
  if (difference(picked, original).pixels < 100) {
    wrong.push_back(stage.name + " the pick changed nothing");
  }
  if (editor != nullptr) {
    patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
    (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);
    scene.settle();
  }
  const auto applied = page_of(std::as_const(scene.document()));
  if (!stage.edited_flat) {
    compare("picked and applied", picked, applied);
  }
  // One undo step for the whole edit.
  if (MainWindowTestAccess::active_session_undo_depth(scene.window) != stored.undo_depth + 1U) {
    wrong.push_back(stage.name + " the edit is not one undo step");
  }
  const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/font-preview-stage.psd"));
  CHECK(MainWindowTestAccess::save_document_to_path(scene.window, path));
  MainWindowTestAccess::open_document_path(scene.window, path);
  scene.canvas = require_canvas(scene.window);
  scene.canvas->set_zoom(stage.zoom);
  scene.settle();
  compare("applied and reopened", applied, page_of(std::as_const(scene.document())));
  editor = open_session(scene, "Words");
  editor->moveCursor(QTextCursor::End);
  QTest::keyClicks(editor, QStringLiteral("x"));
  send_key(*editor, Qt::Key_Backspace);
  (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
  scene.settle();
  if (!stage.edited_flat) {
    compare("applied and edited again", applied, page_of(std::as_const(scene.document())), stage.reopened_tolerance);
  }
  patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
  (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);
  scene.settle();
  compare("applied and applied again", applied, page_of(std::as_const(scene.document())), stage.reopened_tolerance);
  return wrong;
}

void check_stages(const std::vector<StageCase>& stages, bool styles = true) {
  std::vector<std::string> wrong;
  for (const auto& stage : stages) {
    for (const bool style : {false, true}) {
      if (style && !styles) {
        continue;
      }
      auto found = stage_differences(stage, style, 0);
      if (!found.empty()) {
        found = stage_differences(stage, style, stage.repeat_allowance);
      }
      wrong.insert(wrong.end(), found.begin(), found.end());
    }
  }
  for (const auto& line : wrong) {
    std::cout << "  " << line << '\n';
  }
  CHECK(wrong.empty());
}

// That title: letters of several sizes and shifts, some or all of them selected, a caret alone,
// or only the layer. The hover used to give every selected letter the format of the last one.
void ui_font_list_preview_stages_agree_on_mixed_letters() {
  std::vector<StageCase> stages;
  for (const auto& [kind, layers] : {std::pair("box", kTitleBox), std::pair("point", kTitlePoint)}) {
    const std::string name(kind);
    stages.push_back({.name = name + " layer", .layers = layers, .runs = kTitleRuns});
    stages.push_back({.name = name + " caret", .layers = layers, .runs = kTitleRuns, .session = true});
    stages.push_back(
        {.name = name + " word", .layers = layers, .runs = kTitleRuns, .selection = {{2, 6}}, .session = true});
    stages.push_back(
        {.name = name + " two lines", .layers = layers, .runs = kTitleRuns, .selection = {{2, 13}}, .session = true});
    stages.push_back({.name = name + " two lines backward",
                      .layers = layers,
                      .runs = kTitleRuns,
                      .selection = {{13, 2}},
                      .session = true});
    stages.push_back(
        {.name = name + " all", .layers = layers, .runs = kTitleRuns, .selection = {{0, 16}}, .session = true});
  }
  check_stages(stages);
}

// Tracking and leading of their own, a scaled, a turned and a slanted layer, other zooms and views.
void ui_font_list_preview_stages_agree_on_transformed_text() {
  const std::vector<StoryRun> spaced = {{0, 3, 48.0, 0.0, 120, 52.0}, {3, 5, 36.0, 0.0, -40, 52.0},
                                        {8, 8, 44.0, 10.0, 0, 70.0}};
  const auto transformed = [](const char* matrix) {
    return QStringLiteral("d.layers.find(l => l.name === 'Words').transform({matrix: [%1]});")
        .arg(QLatin1String(matrix));
  };
  std::vector<StageCase> stages;
  for (const auto& [kind, layers] : {std::pair("box", kTitleBox), std::pair("point", kTitlePoint)}) {
    const std::string name(kind);
    stages.push_back(
        {.name = name + " spaced", .layers = layers, .runs = spaced, .selection = {{1, 12}}, .session = true});
    for (const auto& [how, matrix] : {std::pair{" scaled", "1.25, 0, 0, 1.25, -20, -25"},
                                      std::pair{" turned", "0.9, 0.2, -0.2, 0.9, 60, -10"},
                                      std::pair{" slanted", "1, 0.03, -0.08, 1, 10, -8"}}) {
      const auto prepare = [script = transformed(matrix)](Scene& scene) {
        CHECK(run_script(scene.window, QStringLiteral("const d = app.activeDocument;\n") + script +
                                           QStringLiteral("\nd.layers.find(l => l.name === 'Words').rerenderText();")));
      };
      stages.push_back({.name = name + how + " layer",
                        .layers = layers,
                        .runs = kTitleRuns,
                        .prepare = prepare,
                        .reopened_tolerance = 6});
      stages.push_back({.name = name + how,
                        .layers = layers,
                        .runs = kTitleRuns,
                        .prepare = prepare,
                        .selection = {{2, 13}},
                        .session = true,
                        .reopened_tolerance = 6});
    }
    if (name == "point") {
      // The title in the reported file: Photoshop's anchor, which the layer keeps, is a few pixels left of
      // the letters, and the text was drawn there again after a save.
      const auto prepare = [script = transformed("0.5625, 0, -0.0387, 0.5625, 60, 60")](Scene& scene) {
        CHECK(run_script(scene.window, QStringLiteral("const d = app.activeDocument;\n") + script +
                                           QStringLiteral("\nd.layers.find(l => l.name === 'Words').rerenderText();")));
        auto& metadata = scene.document().find_layer(scene.layer("Words").id())->metadata();
        metadata[patchy::kLayerMetadataTextFileAnchor] =
            "-5.5 " + metadata.at(patchy::kLayerMetadataTextFirstBaseline);
      };
      stages.push_back({.name = name + " off its anchor",
                        .layers = layers,
                        .runs = kTitleRuns,
                        .prepare = prepare,
                        .selection = {{2, 13}},
                        .session = true,
                        .reopened_tolerance = 6});
    }
    for (const auto& [how, zoom, angle] :
         {std::tuple{" at 50%", 0.5, 0.0}, std::tuple{" at 65%", 0.65, 0.0}, std::tuple{" at 200%", 2.0, 0.0},
          std::tuple{" in a turned view", 1.0, 30.0}}) {
      stages.push_back({.name = name + how,
                        .layers = layers,
                        .runs = kTitleRuns,
                        .selection = {{2, 13}},
                        .session = true,
                        .zoom = zoom,
                        .angle = angle});
    }
  }
  check_stages(stages);
}

// What the layer adds to its letters: effects, a mask, Blend If, a clipping base, a texture placed
// from the layer's own point. The session draws them on its stand-in for the layer.
void ui_font_list_preview_stages_agree_on_layer_settings() {
  const auto with = [](std::function<void(patchy::Layer&)> change) {
    return [change = std::move(change)](Scene& scene) {
      auto* layer = scene.document().find_layer(scene.layer("Words").id());
      CHECK(layer != nullptr);
      change(*layer);
    };
  };
  const auto mask = with([](patchy::Layer& layer) {
    patchy::LayerMask mask;
    mask.bounds = patchy::Rect{0, 0, 640, 360};
    mask.pixels = patchy::PixelBuffer(640, 360, patchy::PixelFormat::gray8());
    for (int y = 0; y < 360; ++y) {
      for (int x = 0; x < 640; ++x) {
        mask.pixels.pixel(x, y)[0] = static_cast<std::uint8_t>(std::min(255, x));
      }
    }
    layer.set_mask(std::move(mask));
  });
  const auto blend_if = with([](patchy::Layer& layer) {
    auto settings = layer.blend_if();
    settings.channels[0].underlying_layer.black_low = 100;
    settings.channels[0].underlying_layer.black_high = 160;
    CHECK(layer.set_blend_if(settings, true));
  });
  const auto clipped = with([](patchy::Layer& layer) { layer.set_clipped(true); });
  const auto behind = QStringLiteral(
      "d.addLayer('Ramp').fillRect(0, 0, 640, 120, '#303030'); d.addLayer('Base').fillRect(120, 60, 300, 200, '#e0c080');\n");
  std::vector<StageCase> stages;
  const auto add = [&](const char* name, std::function<void(Scene&)> prepare) {
    for (const bool session : {false, true}) {
      StageCase stage{.name = std::string(name) + (session ? " session" : " layer"),
                      .layers = behind + kTitleBox,
                      .runs = kTitleRuns,
                      .prepare = prepare,
                      .session = session};
      if (session) {
        stage.selection = {{2, 13}};
      }
      stages.push_back(std::move(stage));
    }
  };
  add("effects", [](Scene& scene) { add_effects(scene, "Words"); });
  for (auto& stage : stages) {
    stage.repeat_allowance = kFreshFaceEdgeWithEffects;
  }
  add("texture", [](Scene& scene) {
    auto& patterns = scene.document().metadata().patterns;
    patchy::PatternResource pattern;
    pattern.id = "patchy-test-checks";
    pattern.name = "Checks";
    pattern.tile = patchy::PixelBuffer(17, 13, patchy::PixelFormat::rgba8());
    for (int y = 0; y < 13; ++y) {
      for (int x = 0; x < 17; ++x) {
        auto* pixel = pattern.tile.pixel(x, y);
        pixel[0] = static_cast<std::uint8_t>(x * 15);
        pixel[1] = static_cast<std::uint8_t>(y * 19);
        pixel[2] = 90;
        pixel[3] = 255;
      }
    }
    patterns.adopt(pattern);
    auto* layer = scene.document().find_layer(scene.layer("Words").id());
    patchy::LayerPatternOverlay overlay;
    overlay.enabled = true;
    overlay.pattern_id = pattern.id;
    layer->layer_style().pattern_overlays.push_back(overlay);
    patchy::set_layer_effects_reference_point(*layer, 7.0, 5.0);
  });
  add("mask", mask);
  add("Blend If", blend_if);
  add("clipped", clipped);
  check_stages(stages);
}

// The other ways text is laid out, with some letters of an open session chosen.
void ui_font_list_preview_stages_agree_on_every_layout() {
  const auto warp = [](Scene& scene) {
    patchy::TextWarp bend;
    bend.style = "warpArc";
    bend.value = 40.0;
    auto* layer = scene.document().find_layer(scene.layer("Words").id());
    CHECK(MainWindowTestAccess::apply_text_warp(scene.window, *layer, bend));
  };
  const std::vector<StoryRun> two_sizes = {{0, 3, 52.0}, {3, 3, 34.0}};
  std::vector<StageCase> stages;
  for (const bool session : {false, true}) {
    const auto selection = session ? std::optional(std::pair{1, 5}) : std::nullopt;
    const std::string how = session ? " session" : " layer";
    stages.push_back({.name = "vertical" + how,
                      .layers = QStringLiteral("d.addTextLayer('Downed', {font: 'Carlito', size: 48, x: 300, y: 30,"
                                               " orientation: 'vertical'}).name = 'Words';"),
                      .runs = two_sizes,
                      .selection = selection,
                      .session = session});
    // Letters off their column on both sides, left of the text's origin too.
    stages.push_back({.name = "vertical with a baseline shift" + how,
                      .layers = QStringLiteral("d.addTextLayer('Downed', {font: 'Carlito', size: 48, x: 300, y: 30,"
                                               " orientation: 'vertical'}).name = 'Words';"),
                      .runs = {{0, 2, 52.0}, {2, 2, 34.0, 60.0}, {4, 2, 44.0, -90.0}},
                      .selection = selection,
                      .session = session});
    stages.push_back(
        {.name = "area" + how,
         .layers = QStringLiteral("d.addTextLayer('Letters inside a wide triangle go in many lines here', {font:"
                                  " 'Carlito', size: 28, area: {subpaths: [{closed: true, anchors: [{x: 320, y: 20},"
                                  " {x: 600, y: 330}, {x: 40, y: 330}]}]}}).name = 'Words';"),
         .runs = {{0, 8, 34.0}, {8, 44, 26.0}},
         .selection = session ? std::optional(std::pair{4, 20}) : std::nullopt,
         .session = session});
    stages.push_back(
        {.name = "path" + how,
         .layers = QStringLiteral("d.addTextLayer('Along a bent line', {font: 'Carlito', size: 44, path: {subpaths:"
                                  " [{closed: false, anchors: [{x: 40, y: 240}, {x: 300, y: 120}, {x: 600, y: 240}]}]}"
                                  "}).name = 'Words';"),
         .runs = {{0, 6, 52.0}, {6, 11, 36.0}},
         .selection = session ? std::optional(std::pair{3, 9}) : std::nullopt,
         .session = session});
    stages.push_back({.name = "warped" + how,
                      .prepare = warp,
                      .selection = selection,
                      .session = session,
                      .edited_flat = true});
    stages.push_back({.name = "centred" + how,
                      .layers = QStringLiteral("d.addTextLayer('Text that wraps in its own box', {font: 'Carlito',"
                                               " size: 40, x: 60, y: 60, box: {width: 300, height: 200}, align:"
                                               " 'center'}).name = 'Words';"),
                      .runs = {{0, 9, 46.0}, {9, 21, 38.0}},
                      .selection = session ? std::optional(std::pair{5, 16}) : std::nullopt,
                      .session = session});
  }
  check_stages(stages);
}

// Nothing in here is the renderer's: only what a session does with the format it types in. A copy
// of a session with letters selected used to write that one format over all of them.
void ui_font_list_preview_stages_agree_on_missing_fonts() {
  const auto runs = [](const QString& first, const QString& second) {
    return std::vector<StoryRun>{{0, 1, 78.0, 0.0, 0, 0.0, first},   {1, 7, 60.0, 26.0, 0, 0.0, first},
                                 {8, 2, 60.0, 0.0, 0, 0.0, second},  {10, 1, 78.0, 42.0, 0, 0.0, second},
                                 {11, 5, 60.0, 72.0, 0, 0.0, second}};
  };
  std::vector<StageCase> stages;
  for (const auto& [kind, layers] : {std::pair("box", kTitleBox), std::pair("point", kTitlePoint)}) {
    const std::string name(kind);
    // The layer was drawn while its fonts were there, and they are gone now.
    const auto lose = [](Scene& scene) {
      auto& metadata = scene.document().find_layer(scene.layer("Words").id())->metadata();
      auto& stored = metadata[patchy::kLayerMetadataTextRuns];
      for (const auto* family : {"Carlito", "Lobster"}) {
        const auto gone = "Uninstalled " + std::string(family);
        for (auto at = stored.find(family); at != std::string::npos; at = stored.find(family, at + gone.size())) {
          stored.replace(at, std::string(family).size(), gone);
        }
      }
      metadata[patchy::kLayerMetadataTextFont] = "Uninstalled Carlito";
    };
    stages.push_back({.name = name + " one missing", .layers = layers, .runs = runs(kBase, kBase), .prepare = lose});
    stages.push_back({.name = name + " two missing", .layers = layers, .runs = runs(kBase, kDisplay), .prepare = lose});
  }
  check_stages(stages, false);
}

// The font of the layer is not on this computer: pointing at a font shows it, with no question, no
// message and no change to the layer.
void ui_font_list_preview_asks_nothing_about_a_missing_font() {
  Scene scene(text_document(kPlainText));
  {
    auto* layer = scene.document().find_layer(scene.layer("Words").id());
    CHECK(layer != nullptr);
    layer->metadata()[patchy::kLayerMetadataTextFont] = kMissing.toStdString();
    auto& runs = layer->metadata()[patchy::kLayerMetadataTextRuns];
    for (auto at = runs.find("Carlito"); at != std::string::npos; at = runs.find("Carlito")) {
      runs.replace(at, 7, kMissing.toStdString());
    }
    MainWindowTestAccess::refresh_layer_ui(scene.window);
    scene.canvas->document_changed();
    MainWindowTestAccess::mark_active_session_saved(scene.window);
  }
  CHECK(scene.fonts->missing_family() == kMissing);
  scene.window.statusBar()->clearMessage();
  const auto before = scene.stored();
  const auto original = scene.frame();
  const auto quiet = [&scene] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (qobject_cast<QDialog*>(widget) != nullptr && widget->isVisible()) {
        return false;
      }
    }
    return scene.window.statusBar()->currentMessage().isEmpty() && scene.editor() == nullptr;
  };
  auto fonts = scene.open_fonts();
  point_at_font(fonts, kPicked);
  const auto shown = scene.frame();
  CHECK(quiet());
  CHECK(difference(shown, original).pixels > 100);
  CHECK((scene.stored() == before));
  CHECK(scene.fonts->missing_family() == kMissing);
  QTest::keyClick(fonts.search, Qt::Key_Escape);
  CHECK(difference(scene.frame(), original).pixels == 0);
  CHECK((scene.stored() == before));

  scene.open_styles();
  if (scene.styles->count() > 1) {
    point_at_style(*scene.styles, scene.styles->itemData(scene.styles->count() - 1).toString());
    scene.settle();
  }
  CHECK(quiet());
  CHECK((scene.stored() == before));
  press_in_style_list(*scene.styles, Qt::Key_Escape);
  CHECK(difference(scene.frame(), original).pixels == 0);
  CHECK((scene.stored() == before));
  CHECK(scene.fonts->missing_family() == kMissing);
}

// Nothing to show: no text selected, a locked layer, a hidden one.
void ui_font_list_preview_leaves_other_documents_alone() {
  Scene scene(text_document(kPlainText + QStringLiteral("\nd.addLayer('Paint').fillRect(400, 200, 80, 80, '#30a060');")));
  scene.select({"Paint"});
  MainWindowTestAccess::mark_active_session_saved(scene.window);
  const auto hover_shows_nothing = [&scene] {
    const auto original = scene.frame();
    const auto before = scene.stored();
    const auto fonts = scene.open_fonts();
    point_at_font(fonts, kPicked);
    CHECK(difference(scene.frame(), original).pixels == 0);
    CHECK((scene.stored() == before));
    QTest::keyClick(fonts.search, Qt::Key_Escape);
    CHECK(difference(scene.frame(), original).pixels == 0);
    CHECK((scene.stored() == before));
  };
  hover_shows_nothing();
  scene.select({"Words"});
  CHECK(run_script(scene.window, QStringLiteral("app.activeDocument.layers.find(l => l.name === 'Words').visible = false;")));
  hover_shows_nothing();
}

// The mask letters of an open Type Mask session change too: they are drawn from the same copy.
void ui_font_list_previews_type_mask_letters() {
  Scene scene(text_document(QStringLiteral("d.addLayer('Paint').fillRect(0, 0, 640, 360, '#30a060');")));
  scene.use_tool("toolTypeMaskAction");
  scene.fonts->setCurrentFont(QFont(kBase));
  QApplication::processEvents();
  const auto at = scene.canvas->widget_position_for_document_point(QPoint(60, 120));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
  auto* editor = scene.editor();
  CHECK(editor != nullptr && scene.canvas->type_mask_overlay_active());
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("Mask"));
  (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
  const auto before = scene.stored();
  const auto fonts = scene.open_fonts();
  point_at_font(fonts, scene.fonts->currentFont().family());
  const auto listed = scene.frame();
  point_at_font(fonts, kDisplay);
  CHECK(difference(scene.frame(), listed).pixels > 100);
  CHECK((scene.stored() == before));
  point_at_font(fonts, scene.fonts->currentFont().family());
  CHECK(difference(scene.frame(), listed).pixels == 0);
  QTest::keyClick(fonts.search, Qt::Key_Escape);
  scene.settle();
  CHECK((scene.stored() == before));
}

// The list is open while something else changes: another tab, an edit, the document going, the
// window going.
void ui_font_list_preview_ends_with_what_it_was_shown_on() {
  auto scene = std::make_optional<Scene>(text_document(kPlainText));
  auto* first = scene->canvas;
  const auto original = scene->frame();
  auto fonts = scene->open_fonts();
  point_at_font(fonts, kPicked);
  scene->settle();
  CHECK(first->document_preview_shown());

  // An edit of the document, here an undo step from a script.
  CHECK(run_script(scene->window, QStringLiteral(
                                      "app.activeDocument.addLayer('Paint').fillRect(400, 200, 80, 80, '#30a060');")));
  CHECK(!first->document_preview_shown());
  point_at_font(fonts, kDisplay);
  scene->settle();
  scene->select({"Words"});
  point_at_font(fonts, kPicked);
  scene->settle();
  CHECK(first->document_preview_shown());

  // Another tab, with a text layer of its own: the list closes with the first one's preview.
  CHECK(run_script(scene->window, text_document(kPlainText)));
  auto* second = require_canvas(scene->window);
  CHECK(second != first);
  scene->canvas = second;
  scene->settle();
  CHECK(!first->document_preview_shown());
  CHECK(!second->document_preview_shown());
  fonts = scene->open_fonts();
  point_at_font(fonts, kDisplay);
  scene->settle();
  CHECK(!first->document_preview_shown());
  CHECK(second->document_preview_shown());
  fonts.popup->close();
  scene->settle();
  CHECK(!second->document_preview_shown());
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene->window) == 0U ||
        scene->layer("Words").metadata().at(patchy::kLayerMetadataTextFont) == kBase.toStdString());

  // The window goes after the style list was open: Qt hides that list once more as it is deleted.
  {
    Scene closed(text_document(kPlainText));
    closed.open_styles();
    press_in_style_list(*closed.styles, Qt::Key_Escape);
    closed.settle();
  }

  // The window goes while the list is open and a font is on its way.
  fonts = scene->open_fonts();
  point_at_font(fonts, kPicked);
  scene.reset();
  QApplication::processEvents();
}

// What reads the document while a font is on show gets the document: an export, a script.
void ui_font_list_preview_is_not_in_the_document() {
  Scene scene(text_document(kPlainText));
  const auto merged = patchy::ui::qimage_from_document(std::as_const(scene.document()), false);
  const auto fonts = scene.open_fonts();
  point_at_font(fonts, kDisplay);
  scene.settle();
  CHECK(scene.canvas->document_preview_shown());
  CHECK(patchy::ui::qimage_from_document(std::as_const(scene.document()), false) == merged);
  CHECK(run_script(scene.window, QStringLiteral("if (app.activeDocument.layers.find(l => l.name === 'Words').textFont"
                                                " !== 'Carlito') { throw new Error('the script sees the hover'); }")));
  fonts.popup->close();
  scene.settle();
}

// The dialogs that use the same picker (Resolve Missing Fonts, Recognize Text) do not turn the
// reports on: pointing reports nothing and Enter picks the current row.
void ui_font_picker_reports_pointed_rows_only_when_asked() {
  const auto restorers = clean_font_settings();
  for (const bool asked : {false, true}) {
    patchy::ui::FontPickerCombo combo;
    combo.setCurrentFont(QFont(kBase));
    combo.show();
    if (asked) {
      combo.set_entry_previews_enabled(true);
    }
    QSignalSpy pointed(&combo, &patchy::ui::FontPickerCombo::entry_previewed);
    QSignalSpy ended(&combo, &patchy::ui::FontPickerCombo::entry_preview_ended);
    combo.showPopup();
    QApplication::processEvents();
    const auto fonts = Scene::visible_fonts();
    CHECK(pointed.isEmpty());
    point_at_font(fonts, kDisplay);
    CHECK(pointed.count() == (asked ? 1 : 0));
    QTest::keyClick(fonts.search, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(combo.currentFont().family() == (asked ? kDisplay : kBase));
    CHECK(ended.count() == (asked ? 1 : 0));
  }
}

// The preview pane's lines for `family`, in the open list. Making it the current row is what the
// arrow keys do; the pane follows the pointer the same way.
QStringList sample_lines(const OpenFontList& fonts, const QString& family) {
  fonts.list->setCurrentIndex(font_row(fonts, family));
  QApplication::processEvents();
  const auto* pane = fonts.popup->findChild<patchy::ui::FontPreviewPane*>(QStringLiteral("textFontPickerPreview"));
  CHECK(pane != nullptr && pane->family() == family);
  return pane->line_texts();
}

bool has_stock_sentence(const QStringList& lines) {
  return std::ranges::any_of(lines, [](const QString& line) { return line.contains(QStringLiteral("quick brown fox")); });
}

// Opens the list, reads the pane for `family` and closes the list again.
QStringList sample_lines_once(Scene& scene, const QString& family) {
  const auto fonts = scene.open_fonts();
  const auto lines = sample_lines(fonts, family);
  fonts.popup->close();
  scene.settle();
  return lines;
}

// Preferences > Tools with the preview on the canvas turned off: pointing and stepping leave the
// canvas alone in both lists, no layout is even started, and a pick is one undo step.
void ui_font_list_canvas_preview_off_changes_only_on_a_pick() {
  Scene scene(text_document(kPlainText));
  MainWindowTestAccess::set_previews_fonts_on_canvas(scene.window, false);
  const auto original = scene.frame();
  const auto before = scene.stored();
  const auto untouched = [&](const QImage& expected, const Stored& stored) {
    CHECK(!MainWindowTestAccess::text_list_preview_pending(scene.window));
    CHECK(!scene.canvas->document_preview_shown());
    CHECK(difference(scene.frame(), expected).pixels == 0);
    CHECK((scene.stored() == stored));
  };

  auto fonts = scene.open_fonts();
  point_at_font(fonts, kDisplay);
  untouched(original, before);
  QTest::keyClick(fonts.search, Qt::Key_Down);
  untouched(original, before);
  QTest::keyClick(fonts.search, Qt::Key_Escape);
  untouched(original, before);

  // Enter takes the current row, not the row the mouse rests on.
  fonts = scene.open_fonts();
  fonts.list->setCurrentIndex(font_row(fonts, kPicked));
  point_at_font(fonts, kDisplay);
  QTest::keyClick(fonts.search, Qt::Key_Return);
  scene.settle();
  CHECK(scene.layer("Words").metadata().at(patchy::kLayerMetadataTextFont) == kPicked.toStdString());
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth + 1U);
  MainWindowTestAccess::undo(scene.window);
  CHECK(difference(scene.frame(), original).pixels == 0);

  fonts = scene.open_fonts();
  point_at_font(fonts, kPicked);
  click_font(fonts, kPicked);
  CHECK(scene.layer("Words").metadata().at(patchy::kLayerMetadataTextFont) == kPicked.toStdString());
  CHECK(difference(scene.frame(), original).pixels > 100);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == before.undo_depth + 1U);
  MainWindowTestAccess::undo(scene.window);
  scene.settle();
  CHECK(difference(scene.frame(), original).pixels == 0);

  // The styles of the first font: it has a Bold on every platform.
  const auto in_font = scene.stored();
  scene.open_styles();
  point_at_style(*scene.styles, QStringLiteral("Bold"));
  untouched(original, in_font);
  press_in_style_list(*scene.styles, Qt::Key_Up);
  press_in_style_list(*scene.styles, Qt::Key_Down);
  untouched(original, in_font);
  press_in_style_list(*scene.styles, Qt::Key_Escape);
  untouched(original, in_font);
  scene.open_styles();
  point_at_style(*scene.styles, QStringLiteral("Bold"));
  press_in_style_list(*scene.styles, Qt::Key_Return);
  scene.settle();
  CHECK(difference(scene.frame(), original).pixels > 100);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == in_font.undo_depth + 1U);

  // The same with the text open in the editor.
  auto* editor = open_session(scene, "Words");
  scene.settle();
  const auto open = scene.stored();
  fonts = scene.open_fonts();
  const auto listed = scene.frame();
  point_at_font(fonts, kDisplay);
  untouched(listed, open);
  click_font(fonts, kDisplay);
  scene.settle();
  CHECK(scene.editor() == editor);
  patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
  (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);
  CHECK(scene.layer("Words").metadata().at(patchy::kLayerMetadataTextFont) == kDisplay.toStdString());
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == open.undo_depth + 1U);
}

// The checkbox: ticked in a new profile, takes effect on OK in the open window, is stored for the
// next one, and Cancel changes nothing.
void ui_preferences_canvas_font_preview_checkbox() {
  Scene scene(text_document(kPlainText));
  const auto visit = [&scene](bool expected, bool wanted, bool accept) {
    patchy::test::ui::when_dialog_visible(QStringLiteral("patchyPreferencesDialog"), [=](QDialog& dialog) {
      CHECK(patchy::test::ui::select_preferences_page(dialog, QStringLiteral("Tools")));
      auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("preferencesPreviewFontsOnCanvasCheck"));
      CHECK(check != nullptr);
      CHECK(!check->toolTip().isEmpty());
      CHECK(check->isChecked() == expected);
      check->setChecked(wanted);
      patchy::test::ui::save_widget_artifact("ui_preferences_canvas_font_preview", dialog);
      accept ? dialog.accept() : dialog.reject();
    });
    require_action(scene.window, "filePreferencesAction")->trigger();
    QApplication::processEvents();
    scene.settle();
  };
  const auto stored = [] {
    return patchy::ui::app_settings().value(kCanvasPreviewKey, true).toBool();
  };
  const auto hover_shows = [&scene] {
    const auto fonts = scene.open_fonts();
    point_at_font(fonts, kPicked);
    scene.settle();
    const bool in_fonts = scene.canvas->document_preview_shown();
    fonts.popup->close();
    scene.settle();
    scene.open_styles();
    point_at_style(*scene.styles, QStringLiteral("Bold"));
    scene.settle();
    CHECK(scene.canvas->document_preview_shown() == in_fonts);
    press_in_style_list(*scene.styles, Qt::Key_Escape);
    scene.settle();
    return in_fonts;
  };
  CHECK(!patchy::ui::app_settings().contains(kCanvasPreviewKey));
  CHECK(hover_shows());
  visit(true, false, /*accept=*/false);
  CHECK(stored());
  CHECK(hover_shows());
  visit(true, false, /*accept=*/true);
  CHECK(!stored());
  CHECK(!hover_shows());
  {
    MainWindow next;
    show_window(next);
    CHECK(!MainWindowTestAccess::previews_fonts_on_canvas(next));
  }
  visit(false, true, /*accept=*/false);
  CHECK(!stored());
  CHECK(!hover_shows());
  visit(false, true, /*accept=*/true);
  CHECK(stored());
  CHECK(hover_shows());
}

// The list's sample area shows the start of the text a pick would change, read each time the list
// opens; without one it keeps the stock sentence. Nothing in the document or the session changes.
void ui_font_list_sample_shows_the_text_a_pick_would_change() {
  Scene scene(text_document(QStringLiteral(
      "d.addLayer('Paint').fillRect(400, 200, 80, 80, '#30a060');\n"
      "d.addTextLayer('Lower words', {font: 'Carlito', size: 40, x: 60, y: 220}).name = 'Lower';\n"
      "d.addTextLayer('Word art\\n  on two lines', {font: 'Carlito', size: 48, x: 60, y: 40}).name = 'Words';")));
  const auto before = scene.stored();
  auto fonts = scene.open_fonts();
  for (const auto& family : {kBase, kPicked, kDisplay}) {
    const auto lines = sample_lines(fonts, family);
    CHECK(lines.value(0) == family);
    CHECK(lines.value(1) == QStringLiteral("Word art on two lines"));
    CHECK(!has_stock_sentence(lines));
  }
  point_at_font(fonts, kDisplay);
  scene.settle();
  patchy::test::ui::save_widget_artifact("ui_font_list_own_text_sample", *fonts.popup);
  fonts.popup->close();
  scene.settle();
  CHECK((scene.stored() == before));

  // The same with the preview on the canvas turned off.
  MainWindowTestAccess::set_previews_fonts_on_canvas(scene.window, false);
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Word art on two lines"));
  MainWindowTestAccess::set_previews_fonts_on_canvas(scene.window, true);

  // Several selected layers: the active one, else the topmost text layer of the selection.
  scene.select({"Words", "Lower"});
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Lower words"));
  scene.select({"Lower", "Words"});
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Word art on two lines"));
  scene.select({"Lower", "Words", "Paint"});
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Word art on two lines"));
  // No text layer in the selection.
  scene.select({"Paint"});
  CHECK(has_stock_sentence(sample_lines_once(scene, kPicked)));

  // An open session: its selected letters, or all of it. Its changes show without a commit.
  auto* editor = open_session(scene, "Words");
  auto cursor = editor->textCursor();
  cursor.setPosition(0);
  cursor.setPosition(4, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  scene.settle();
  const auto selected = scene.stored();
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Word"));
  CHECK((scene.stored() == selected));
  cursor.clearSelection();
  editor->setTextCursor(cursor);
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Word art on two lines"));
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("Fresh letters"));
  (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Fresh letters"));
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("   "));
  (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
  CHECK(has_stock_sentence(sample_lines_once(scene, kPicked)));
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("Kept"));
  patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
  (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Kept"));

  // A new session shows "Type" until something is typed: that is not the user's text.
  const auto at = scene.canvas->widget_position_for_document_point(QPoint(400, 320));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
  editor = scene.editor();
  CHECK(editor != nullptr && editor->toPlainText() == QStringLiteral("Type"));
  CHECK(has_stock_sentence(sample_lines_once(scene, kPicked)));
  editor->selectAll();
  editor->insertPlainText(QStringLiteral("Typed"));
  (void)patchy::test::ui::wait_for_text_editor_settled(*scene.canvas, 3000);
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Typed"));
  patchy::test::ui::send_key_press(*editor, Qt::Key_Return, Qt::ControlModifier);
  (void)patchy::test::ui::wait_for_text_editor_closed(*scene.canvas, 3000);

  // Another document has its own text, or none.
  CHECK(run_script(scene.window, text_document(QStringLiteral(
                                     "d.addTextLayer('Other page', {font: 'Carlito', size: 48, x: 60, y: 40});"))));
  scene.canvas = require_canvas(scene.window);
  scene.settle();
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Other page"));
  CHECK(run_script(scene.window, text_document(QString())));
  scene.canvas = require_canvas(scene.window);
  scene.settle();
  CHECK(has_stock_sentence(sample_lines_once(scene, kPicked)));
}

// One line of a bounded length, cut only between whole characters.
void ui_font_sample_line_keeps_whole_characters() {
  using patchy::ui::font_sample_line;
  CHECK(font_sample_line(QStringLiteral(" \t\r\n Word\u2029\u00A0 art\r\n\r\n here \u2028")) ==
        QStringLiteral("Word art here"));
  CHECK(font_sample_line(QString()).isEmpty());
  CHECK(font_sample_line(QStringLiteral(" \n\t\u3000 ")).isEmpty());
  CHECK(font_sample_line(QStringLiteral("\u200D\u200D \u200F")).isEmpty());

  const auto story = QStringLiteral("Several words, over and over. ").repeated(2000);
  const auto start = font_sample_line(story);
  CHECK(start.size() >= 100 && start.size() <= 120);
  CHECK(story.startsWith(start) && !start.endsWith(QLatin1Char(' ')));
  CHECK(font_sample_line(QStringLiteral("\n").repeated(200000) + QStringLiteral("Late")) == QStringLiteral("Late"));

  // The odd letter in front puts the limit inside a character of two units.
  const auto script_letters = font_sample_line(QStringLiteral("x") + QStringLiteral("\U0001D49C").repeated(200));
  CHECK(script_letters.size() == 119 && script_letters.back().isLowSurrogate());
  const auto accents = font_sample_line(QStringLiteral("x") + QStringLiteral("e\u0301").repeated(200));
  CHECK(accents.size() == 119 && accents.back() == QChar(0x0301));
  const auto family = QStringLiteral("\U0001F468\u200D\U0001F469\u200D\U0001F467");
  const auto families = font_sample_line(family.repeated(100));
  CHECK(!families.isEmpty() && families.size() <= 120 && families.size() % family.size() == 0);
  // One letter under more marks than are kept has no place to cut.
  CHECK(font_sample_line(QStringLiteral("a") + QStringLiteral("\u0301").repeated(500)).isEmpty());
}

// The user's text shows only in a font that draws every letter of it itself, whatever its script.
// It is never thinned out, and no other font fills in.
void ui_font_list_sample_needs_every_letter() {
  const auto settings = clean_font_settings();
  patchy::ui::FontPickerCombo picker;
  const auto pane_lines = [&picker](const QString& text, const QString& family) {
    patchy::ui::FontPreviewPane pane(picker, nullptr);
    pane.set_own_text(patchy::ui::font_sample_line(text));
    pane.set_family(family);
    return std::pair(pane.line_texts(), pane.footer_text());
  };
  const auto stock = pane_lines(QString(), kBase).first;
  CHECK(has_stock_sentence(stock));

  // Greek and Cyrillic: Carlito draws both, Lobster has no Greek alphabet.
  const auto greek = QStringLiteral("Ωμέγα και άλφα");
  CHECK(pane_lines(greek, kBase).first.value(1) == greek);
  CHECK(!has_stock_sentence(pane_lines(greek, kBase).first));
  CHECK(!pane_lines(greek, kDisplay).first.contains(greek));
  CHECK(has_stock_sentence(pane_lines(greek, kDisplay).first));
  const auto russian = QStringLiteral("Летний день");
  CHECK(pane_lines(russian, kBase).first.value(1) == russian);
  // An accent typed as a mark of its own is drawn with its letter.
  const auto accent = QStringLiteral("Cafe\u0301");
  CHECK(pane_lines(accent, kBase).first.value(1) == accent);

  // One letter the font lacks, at the end or among others, or emoji.
  for (const auto& text : {QStringLiteral("Summer \u590F"), QStringLiteral("\U0001F389 Party"),
                           QStringLiteral("Party \U0001F468\u200D\U0001F469\u200D\U0001F467 time")}) {
    CHECK(pane_lines(text, kBase).first == stock);
  }

  // Korean in a Korean font: the text, and the script's own stock sample does not repeat it.
  const auto korean_font = QStringLiteral("NanumGothic");
  CHECK(QFontDatabase::addApplicationFont(
            QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/nanum_gothic/NanumGothic-Regular.ttf")) >= 0);
  const auto korean = QStringLiteral("여름 바다 여행");
  const auto hangul_lines = [](const QStringList& lines) {
    return std::ranges::count_if(lines, [](const QString& line) {
      return std::ranges::any_of(line, [](QChar ch) { return ch.script() == QChar::Script_Hangul; });
    });
  };
  const auto in_korean_font = pane_lines(korean, korean_font);
  CHECK(in_korean_font.first.contains(korean));
  CHECK(hangul_lines(in_korean_font.first) == 1);
  CHECK(!has_stock_sentence(in_korean_font.first));
  if (QFontDatabase::writingSystems(korean_font).contains(QFontDatabase::Korean)) {
    CHECK(in_korean_font.second.contains(QFontDatabase::writingSystemName(QFontDatabase::Korean)));
    // Latin text there keeps the Korean sample.
    CHECK(hangul_lines(pane_lines(QStringLiteral("Word art"), korean_font).first) == 1);
  }
  CHECK(pane_lines(korean, kBase).first == stock);

  // A symbol font draws signs for letters and digits: its glyph sample stays as it is.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Wingdings);
  const auto symbols = QStringLiteral("Wingdings");
  if (QFontDatabase::families().contains(symbols) &&
      !QFontDatabase::writingSystems(symbols).contains(QFontDatabase::Latin)) {
    const auto glyphs = pane_lines(QString(), symbols).first;
    CHECK(pane_lines(QStringLiteral("Word art"), symbols).first == glyphs);
    CHECK(pane_lines(QStringLiteral("2026"), symbols).first == glyphs);
  }
}

// Resolve Missing Fonts and Recognize Text use the same list for other text than the selected
// layer's: their sample stays the stock sentence.
void ui_font_picker_in_dialogs_keeps_the_stock_sample() {
  const patchy::test::ui::SettingsGroupRestorer ocr_settings(QStringLiteral("ocr"));
  Scene scene(text_document(kPlainText));
  CHECK(sample_lines_once(scene, kPicked).value(1) == QStringLiteral("Word art"));
  int seen = 0;
  const auto check_picker = [&seen](const char* name) {
    return [&seen, name](QDialog& dialog) {
      const auto reject = qScopeGuard([&dialog] { dialog.reject(); });
      auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(QLatin1String(name));
      CHECK(picker != nullptr);
      picker->showPopup();
      QApplication::processEvents();
      const auto fonts = Scene::visible_fonts();
      const auto lines = sample_lines(fonts, kPicked);
      fonts.popup->close();
      CHECK(has_stock_sentence(lines));
      CHECK(!lines.contains(QStringLiteral("Word art")));
      ++seen;
    };
  };
  patchy::ui::MissingFontEntry entry;
  entry.family = kMissing;
  entry.layer_count = 1;
  entry.suggested = kBase;
  entry.recommended = kBase;
  patchy::test::ui::when_dialog_visible(QStringLiteral("missingFontsDialog"),
                                        check_picker("missingFontReplacementCombo0"));
  (void)patchy::ui::run_missing_fonts_dialog(&scene.window, {entry}, true);
  QApplication::processEvents();
  CHECK(seen == 1);

  patchy::ocr::FakeEngineConfig config;
  config.languages = {{"en-US", "English (United States)"}};
  const patchy::test::ui::ScopedOcrEngines engines({patchy::ocr::make_fake_engine(std::move(config))});
  patchy::test::ui::when_dialog_visible(QStringLiteral("recognizeTextDialog"), check_picker("recognizeTextFontCombo"));
  require_action(scene.window, "typeRecognizeTextAction")->trigger();
  QApplication::processEvents();
  CHECK(seen == 2);
  scene.settle();
}

}  // namespace

std::vector<patchy::test::TestCase> font_canvas_preview_tests() {
  return {
      {"ui_font_list_shows_the_pointed_font_on_the_canvas", ui_font_list_shows_the_pointed_font_on_the_canvas},
      {"ui_font_list_preview_follows_the_keyboard", ui_font_list_preview_follows_the_keyboard},
      {"ui_style_list_preview_follows_the_keyboard", ui_style_list_preview_follows_the_keyboard},
      {"ui_font_list_preview_ignores_what_the_user_did_not_point_at",
       ui_font_list_preview_ignores_what_the_user_did_not_point_at},
      {"ui_font_list_previews_the_selection_of_an_open_session",
       ui_font_list_previews_the_selection_of_an_open_session},
      {"ui_font_list_previews_a_whole_open_session", ui_font_list_previews_a_whole_open_session},
      {"ui_font_list_previews_every_selected_text_layer", ui_font_list_previews_every_selected_text_layer},
      {"ui_font_list_preview_keeps_mixed_formatting", ui_font_list_preview_keeps_mixed_formatting},
      {"ui_font_list_preview_matches_the_pick_for_every_kind_of_text",
       ui_font_list_preview_matches_the_pick_for_every_kind_of_text},
      {"ui_font_list_preview_matches_the_pick_with_layer_effects",
       ui_font_list_preview_matches_the_pick_with_layer_effects},
      {"ui_font_list_preview_matches_the_pick_on_warped_text", ui_font_list_preview_matches_the_pick_on_warped_text},
      {"ui_font_list_preview_matches_the_pick_in_a_palette_document",
       ui_font_list_preview_matches_the_pick_in_a_palette_document},
      {"ui_font_list_preview_matches_the_pick_in_cmyk_proof", ui_font_list_preview_matches_the_pick_in_cmyk_proof},
      {"ui_font_list_preview_matches_the_pick_zoomed_out_and_turned",
       ui_font_list_preview_matches_the_pick_zoomed_out_and_turned},
      {"ui_font_list_preview_stages_agree_on_mixed_letters", ui_font_list_preview_stages_agree_on_mixed_letters},
      {"ui_font_list_preview_stages_agree_on_transformed_text",
       ui_font_list_preview_stages_agree_on_transformed_text},
      {"ui_font_list_preview_stages_agree_on_layer_settings", ui_font_list_preview_stages_agree_on_layer_settings},
      {"ui_font_list_preview_stages_agree_on_every_layout", ui_font_list_preview_stages_agree_on_every_layout},
      {"ui_font_list_preview_stages_agree_on_missing_fonts", ui_font_list_preview_stages_agree_on_missing_fonts},
      {"ui_font_list_preview_asks_nothing_about_a_missing_font",
       ui_font_list_preview_asks_nothing_about_a_missing_font},
      {"ui_font_list_preview_leaves_other_documents_alone", ui_font_list_preview_leaves_other_documents_alone},
      {"ui_font_list_previews_type_mask_letters", ui_font_list_previews_type_mask_letters},
      {"ui_font_list_preview_ends_with_what_it_was_shown_on", ui_font_list_preview_ends_with_what_it_was_shown_on},
      {"ui_font_list_preview_is_not_in_the_document", ui_font_list_preview_is_not_in_the_document},
      {"ui_font_picker_reports_pointed_rows_only_when_asked", ui_font_picker_reports_pointed_rows_only_when_asked},
      {"ui_font_list_canvas_preview_off_changes_only_on_a_pick",
       ui_font_list_canvas_preview_off_changes_only_on_a_pick},
      {"ui_preferences_canvas_font_preview_checkbox", ui_preferences_canvas_font_preview_checkbox},
      {"ui_font_list_sample_shows_the_text_a_pick_would_change",
       ui_font_list_sample_shows_the_text_a_pick_would_change},
      {"ui_font_sample_line_keeps_whole_characters", ui_font_sample_line_keeps_whole_characters},
      {"ui_font_list_sample_needs_every_letter", ui_font_list_sample_needs_every_letter},
      {"ui_font_picker_in_dialogs_keeps_the_stock_sample", ui_font_picker_in_dialogs_keeps_the_stock_sample},
  };
}
