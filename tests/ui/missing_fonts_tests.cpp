// Missing fonts: the Resolve Missing Fonts dialog (GitHub issue 169), the substitution prompt on
// hidden layers (177), the layer badge during a session (178) and the options-bar font new type
// starts in (180), the bar naming a missing family (652), Type > Replace All Missing Fonts and
// Update All Text Layers (686), and the replacements the dialog remembers (692). See
// docs/font-resolution-missing-fonts.md, "Missing fonts".
#include "core/layer_metadata.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/font_family_filters.hpp"
#include "ui/font_picker.hpp"
#include "ui/font_face_name_index.hpp"
#include "ui/font_replacement_memory.hpp"
#include "ui/localization.hpp"
#include "ui/fontconfig_font_class.hpp"
#include "ui/main_window.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/missing_fonts_dialog.hpp"
#include "ui/script_engine.hpp"
#include "ui/qt_paths.hpp"
#include "ui/text_font_service.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QDialog>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QFrame>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QStringList>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QUrl>

#include <QElapsedTimer>
#include <QGuiApplication>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <thread>
#include <tuple>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

const QString kMissing = QStringLiteral("PatchyDefinitelyMissingFont123456");
const QString kOtherMissing = QStringLiteral("PatchyAnotherMissingFace98765");

patchy::Layer missing_font_text_layer(patchy::Document& document, const std::string& name, const QString& family,
                                      int top, bool visible = true) {
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer layer(document.allocate_layer_id(), name, std::move(pixels));
  layer.set_bounds(patchy::Rect{40, top, 118, 36});
  layer.set_visible(visible);
  layer.metadata()[patchy::kLayerMetadataText] = name;
  layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  return layer;
}

patchy::Document white_document() {
  patchy::Document document(320, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  return document;
}

QString layer_font(MainWindow& window, patchy::LayerId id) {
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  if (layer == nullptr) {
    return {};
  }
  const auto found = layer->metadata().find(patchy::kLayerMetadataTextFont);
  return found == layer->metadata().end() ? QString() : QString::fromStdString(found->second);
}

QLabel* content_thumbnail(QListWidget& layers, const QString& name) {
  auto* item = require_layer_item(layers, name);
  auto* row = item == nullptr ? nullptr : layers.itemWidget(item);
  return row == nullptr ? nullptr : row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
}

// Answers a missing-font message box once it appears (the substitution prompt opens from a
// deferred edit, so a single zero-delay timer can run before it exists). Gives up after
// `attempts` polls.
//
// One answerer at a time, as for the Missing Fonts dialog poller below: arming one retires every
// earlier one. An answerer armed to prove no prompt opens outlives its quiet wait on a slow host
// (its 20 ms timers run late), and it answered a later test's prompt first, so that test's own
// count stayed 0 and its answerer took the prompt of the test after (Windows ARM64).
int& message_box_answerer_generation() {
  static int generation = 0;
  return generation;
}

void poll_and_answer_message_box(QString object_name, bool accept, std::shared_ptr<int> answered, int attempts,
                                 int generation) {
  QTimer::singleShot(20, [object_name, accept, answered, attempts, generation] {
    if (generation != message_box_answerer_generation()) {
      return;
    }
    if (auto* question = find_top_level_dialog(object_name);
        question != nullptr && object_name == QStringLiteral("missingTextFontDialog")) {
      ++*answered;
      answer_missing_font_question(*question, accept);
      return;
    }
    auto* dialog = qobject_cast<QMessageBox*>(find_top_level_dialog(object_name));
    if (dialog == nullptr) {
      if (attempts > 0) {
        poll_and_answer_message_box(object_name, accept, answered, attempts - 1, generation);
      }
      return;
    }
    ++*answered;
    if (!accept) {
      dialog->button(QMessageBox::Cancel)->click();
      return;
    }
    for (auto* button : dialog->findChildren<QPushButton*>()) {
      if (dialog->buttonRole(button) == QMessageBox::AcceptRole) {
        button->click();
        return;
      }
    }
  });
}

void answer_message_box(QString object_name, bool accept, std::shared_ptr<int> answered, int attempts = 100) {
  const int generation = ++message_box_answerer_generation();
  poll_and_answer_message_box(std::move(object_name), accept, std::move(answered), attempts, generation);
}

void answer_missing_font_prompt(bool accept, std::shared_ptr<int> answered) {
  answer_message_box(QStringLiteral("missingTextFontDialog"), accept, std::move(answered));
}

// Polls for the Missing Fonts dialog and hands it to `act` (which must close it). Guarded: a
// failed check in `act` is recorded and the dialog rejected, never thrown through Qt's event
// dispatch (macOS aborts there). A dialog that never shows is not a failure here: some callers
// arm it to prove none opens.
//
// One poller at a time: arming a new one retires every earlier one, and so does
// retire_missing_fonts_dialog_pollers. A poller armed to prove no dialog opens can outlive its
// quiet wait (20 ms timers run late on a busy host). It then closed the next step's dialog, and
// that step's own poller, left without one, closed the first dialog of the test after, whose
// count stayed 0.
int& missing_fonts_dialog_poller_generation() {
  static int generation = 0;
  return generation;
}

void retire_missing_fonts_dialog_pollers() { ++missing_fonts_dialog_poller_generation(); }

void poll_for_missing_fonts_dialog(std::function<void(QDialog&)> act, std::shared_ptr<int> seen, int attempts,
                                   int generation) {
  QTimer::singleShot(20, guarded([act = std::move(act), seen, attempts, generation]() mutable {
    if (generation != missing_fonts_dialog_poller_generation()) {
      return;
    }
    auto* dialog = find_top_level_dialog(QStringLiteral("missingFontsDialog"));
    if (dialog == nullptr || !dialog->isVisible()) {
      if (attempts > 0) {
        poll_for_missing_fonts_dialog(std::move(act), seen, attempts - 1, generation);
      }
      return;
    }
    ++*seen;
    act(*dialog);
  }));
}

void handle_missing_fonts_dialog(std::function<void(QDialog&)> act, std::shared_ptr<int> seen, int attempts = 100) {
  retire_missing_fonts_dialog_pollers();
  poll_for_missing_fonts_dialog(std::move(act), std::move(seen), attempts, missing_fonts_dialog_poller_generation());
}

// The dialog row whose name label reads `family`: its index, or -1.
int missing_font_row(QDialog& dialog, const QString& family) {
  for (int index = 0; index < 32; ++index) {
    auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingFontName%1").arg(index));
    if (name == nullptr) {
      return -1;
    }
    // The label shows only the family part of a name with a style (issue 669); the property
    // holds the whole name.
    if (name->property(patchy::ui::kMissingFontFullNameProperty).toString() == family) {
      return index;
    }
  }
  return -1;
}

// Clears the replacements Resolve Missing Fonts remembers (GitHub issue 692) for one test and puts
// the stored value back afterwards, so nothing a test picks reaches another test's dialog.
struct ReplacementMemoryReset {
  ReplacementMemoryReset() { patchy::ui::clear_remembered_font_replacements(); }
  SettingsValueRestorer restorer{QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey)};
};

// Installed families that draw Latin text and that the font picker lists, under the names the
// font database gives them. The faces the suite registers come first (three on Windows: Arial,
// Segoe UI, Calibri), then whatever else the host lists; never a private family (macOS lists
// ".AppleSystemUIFont" and its kind, which the picker leaves out).
QStringList latin_text_families() {
  QStringList out;
  const auto consider = [&out](const QString& family) {
    const auto listed = patchy::ui::available_text_family_match(family);
    if (!listed.has_value() || *listed != family || out.contains(family) || QFontDatabase::isPrivateFamily(family) ||
        !QFontDatabase::writingSystems(family).contains(QFontDatabase::Latin)) {
      return;
    }
    QStringList cannot_draw;
    patchy::ui::append_missing_text_family(cannot_draw, family, QStringLiteral("Headline"));
    if (cannot_draw.isEmpty()) {
      out.append(family);
    }
  };
  for (const auto& family :
       {patchy::test::visual_test_font().family(), QStringLiteral("Arial"), QStringLiteral("Segoe UI"),
        QStringLiteral("Calibri"), QStringLiteral("Liberation Sans"), QStringLiteral("DejaVu Sans"),
        QStringLiteral("Verdana"), QStringLiteral("Courier New"), QStringLiteral("Times New Roman"),
        QStringLiteral("Georgia")}) {
    consider(family);
  }
  for (const auto& family : patchy::ui::font_families_without_foundries(QFontDatabase::families())) {
    consider(family);
  }
  return out;
}

// The issue 669 reporter's font, for the screenshots; the made-up name where a host has it.
QString screenshot_missing_font() {
  const auto museo = QStringLiteral("Museo Sans Rounded 500");
  return patchy::ui::available_text_family_match(museo).has_value() ||
                 patchy::ui::available_text_family_style_match(museo).has_value()
             ? kMissing
             : museo;
}

// One row of the Missing Fonts dialog; a line the row does not show is null.
struct MissingFontRow {
  QCheckBox* check{nullptr};
  patchy::ui::FontPickerCombo* picker{nullptr};
  QLabel* suggestion{nullptr};
  QLabel* chosen_before{nullptr};
  QLabel* no_symbol_match{nullptr};
  QPushButton* resolve{nullptr};
};

MissingFontRow missing_font_row_widgets(QDialog& dialog, const QString& family) {
  const auto index = missing_font_row(dialog, family);
  CHECK(index >= 0);
  if (index < 0) {
    return {};
  }
  return MissingFontRow{
      dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(index)),
      dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo%1").arg(index)),
      dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion%1").arg(index)),
      dialog.findChild<QLabel*>(QStringLiteral("missingFontChosenBefore%1").arg(index)),
      dialog.findChild<QLabel*>(QStringLiteral("missingFontNoSymbolMatch%1").arg(index)),
      dialog.findChild<QPushButton*>(QStringLiteral("missingFontsResolveButton"))};
}

// The extra sections on top of a picker's open list (GitHub issue 692), read from the popup's
// rows: each header with the families under it and the note beside each. Opens and closes the
// popup; `artifact` saves an image of it.
struct PickerSection {
  QString title;
  QStringList families;
  QStringList notes;
};

std::vector<PickerSection> picker_extra_sections(patchy::ui::FontPickerCombo& picker, const char* artifact = nullptr) {
  std::vector<PickerSection> sections;
  picker.showPopup();
  QApplication::processEvents();
  QWidget* popup = nullptr;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QLatin1String(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      popup = widget;
    }
  }
  CHECK(popup != nullptr);
  if (popup == nullptr) {
    return sections;
  }
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(list != nullptr);
  if (list != nullptr) {
    const auto* model = list->model();
    for (int row = 0; row < model->rowCount(); ++row) {
      const auto index = model->index(row, 0);
      const auto kind = static_cast<patchy::ui::FontPickerRowKind>(index.data(patchy::ui::kFontPickerRowKindRole).toInt());
      if (kind == patchy::ui::FontPickerRowKind::extra_section_header) {
        sections.push_back(PickerSection{index.data(Qt::DisplayRole).toString(), {}, {}});
      } else if (kind == patchy::ui::FontPickerRowKind::family && !sections.empty() &&
                 index.data(patchy::ui::kFontPickerExtraSectionRole).toInt() >= 0) {
        sections.back().families.append(index.data(Qt::DisplayRole).toString());
        sections.back().notes.append(index.data(patchy::ui::kFontPickerRowNoteRole).toString());
      }
    }
  }
  if (artifact != nullptr) {
    save_widget_artifact(artifact, *popup);
  }
  popup->close();
  QApplication::processEvents();
  return sections;
}

// A real type layer (a synthetic one carries no layout, so the writer stores no TySh) typed into a
// new "Source" document of `window` in the suite's Latin font, saved as PSD, then its family
// renamed in the bytes to one no machine has: same length, so every length prefix still holds.
// ASCII and UTF-16BE cover EngineData, descriptors and Txt2. Empty on failure.
// `renamed_stem` replaces the family's first word (same length); empty picks a made-up name.
// `source_family` types the text in another installed family than the suite's Latin font.
std::vector<std::uint8_t> psd_with_missing_font(MainWindow& window, const QString& text,
                                                const QString& renamed_stem = QString(),
                                                const QString& source_family = QString()) {
  window.add_document_session(white_document(), QStringLiteral("Source"));
  const auto family = source_family.isEmpty() ? patchy::test::visual_test_font().family() : source_family;
  auto* combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  CHECK(combo != nullptr);
  if (combo == nullptr) {
    return {};
  }
  combo->setCurrentFont(QFont(family));
  MainWindowTestAccess::add_text_at(window, QPoint(40, 60));
  QApplication::processEvents();
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return {};
  }
  QTest::keyClicks(editor, text);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  process_events_for(150);
  auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  const auto stem = family.section(QLatin1Char(' '), 0, 0);
  const auto renamed =
      renamed_stem.isEmpty() ? QStringLiteral("Qzxqzxqzxqzxqzxqzx").left(stem.size()) : renamed_stem;
  CHECK(renamed.size() == stem.size());
  if (renamed.size() != stem.size()) {
    return {};
  }
  std::size_t replaced = 0;
  const auto replace_all = [&bytes, &replaced](const std::vector<std::uint8_t>& from, const std::vector<std::uint8_t>& to) {
    for (auto it = std::search(bytes.begin(), bytes.end(), from.begin(), from.end()); it != bytes.end();
         it = std::search(it + static_cast<std::ptrdiff_t>(to.size()), bytes.end(), from.begin(), from.end())) {
      std::copy(to.begin(), to.end(), it);
      ++replaced;
    }
  };
  std::vector<std::uint8_t> ascii_from, ascii_to, wide_from, wide_to;
  for (qsizetype index = 0; index < stem.size(); ++index) {
    ascii_from.push_back(static_cast<std::uint8_t>(stem[index].unicode()));
    ascii_to.push_back(static_cast<std::uint8_t>(renamed[index].unicode()));
    wide_from.insert(wide_from.end(), {0, static_cast<std::uint8_t>(stem[index].unicode())});
    wide_to.insert(wide_to.end(), {0, static_cast<std::uint8_t>(renamed[index].unicode())});
  }
  replace_all(ascii_from, ascii_to);
  replace_all(wide_from, wide_to);
  CHECK(replaced > 0);
  return bytes;
}

std::optional<patchy::LayerId> first_text_layer_id(const std::vector<patchy::Layer>& layers) {
  for (const auto& layer : layers) {
    if (patchy::layer_is_text(layer)) {
      return layer.id();
    }
    if (const auto child = first_text_layer_id(layer.children()); child.has_value()) {
      return child;
    }
  }
  return std::nullopt;
}

bool payload_names(const patchy::UnknownPsdBlock& block, const QString& name) {
  std::vector<std::uint8_t> needle;
  for (const auto ch : name) {
    needle.push_back(static_cast<std::uint8_t>(ch.unicode() >> 8));
    needle.push_back(static_cast<std::uint8_t>(ch.unicode() & 0xff));
  }
  return std::search(block.payload.begin(), block.payload.end(), needle.begin(), needle.end()) != block.payload.end();
}

// GitHub issue 180: a layer set in a missing font mirrors that family into the options bar,
// where the combo shows another row while currentFont() keeps the missing name. New type in
// another document then came out in the missing font instead of the one the bar showed.
void ui_new_text_uses_the_options_bar_font_after_a_missing_font_layer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto first = white_document();
  const auto missing_id = first.add_layer(missing_font_text_layer(first, "Missing", kMissing, 40)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(first), QStringLiteral("Has Missing Font"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  CHECK(layer_list != nullptr && combo != nullptr);
  if (layer_list == nullptr || combo == nullptr) {
    return;
  }
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Missing")));
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::document(window).active_layer_id() == missing_id);
  // The bar mirrors the layer: the combo cannot select the missing family, so it parks on another
  // row and the closed control names the missing family (issue 652).
  CHECK(combo->currentFont().family() == kMissing);
  CHECK(combo->currentText() == kMissing);
  CHECK(combo->itemText(combo->currentIndex()) != kMissing);

  window.add_document_session(white_document(), QStringLiteral("Fresh"));
  QApplication::processEvents();
  const auto shown = combo->currentText();
  CHECK(!shown.isEmpty() && shown != kMissing);
  CHECK(combo->currentFont().family() == shown);

  MainWindowTestAccess::add_text_at(window, QPoint(60, 60));
  QApplication::processEvents();
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.documentTextFamily").toString() == shown);
  QTest::keyClicks(editor, QStringLiteral("New"));
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  process_events_for(150);
  const auto active = MainWindowTestAccess::document(window).active_layer_id();
  CHECK(active.has_value());
  if (active.has_value()) {
    CHECK(layer_font(window, *active) == shown);
  }
}

// GitHub issue 652: the closed family control names a selected layer's missing family in italics
// with the missing-font badge and a tooltip, instead of showing some installed family. Selecting a
// layer in an installed font or no text layer clears it, and so does any pick from the popup; new
// type still starts in the installed row the control is parked on.
void ui_options_bar_names_a_missing_font_family() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document = white_document();
  const auto installed = patchy::ui::default_text_family();
  // A plausible name for the screenshots; the test's own made-up name where a host has it.
  const auto missing = patchy::ui::available_text_family_match(QStringLiteral("Brightwell Sans")).has_value()
                           ? kMissing
                           : QStringLiteral("Brightwell Sans");
  const auto missing_id = document.add_layer(missing_font_text_layer(document, "Missing", missing, 40)).id();
  const auto installed_id = document.add_layer(missing_font_text_layer(document, "Installed", installed, 120)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Missing Font Bar"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* picker = window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
  auto* edit = picker == nullptr ? nullptr : picker->lineEdit();
  CHECK(layer_list != nullptr && picker != nullptr && edit != nullptr);
  if (layer_list == nullptr || picker == nullptr || edit == nullptr) {
    return;
  }
  const auto badge = [edit] { return edit->findChild<QAction*>(QStringLiteral("textFontMissingBadge")); };
  const auto select = [&](const QString& name) {
    layer_list->setCurrentItem(require_layer_item(*layer_list, name));
    QApplication::processEvents();
  };
  const auto check_shows_missing = [&] {
    CHECK(picker->missing_family() == missing);
    CHECK(edit->text() == missing);
    CHECK(edit->font().italic());
    CHECK(edit->cursorPosition() == 0);  // the name reads from its start
    CHECK(badge() != nullptr);
    if (auto* action = badge(); action != nullptr) {
      CHECK(!action->icon().isNull());
      CHECK(action->toolTip() == edit->toolTip());
    }
    CHECK(edit->toolTip() == QStringLiteral("Font is missing on this computer: %1").arg(missing));
    // The row stays an installed family: the popup and new type start from it.
    const auto row = picker->row_family();
    CHECK(!row.isEmpty() && row != missing);
    CHECK(patchy::ui::available_text_family_match(row).has_value());
  };
  const auto check_plain = [&] {
    CHECK(picker->missing_family().isEmpty());
    CHECK(edit->text() != missing);
    CHECK(edit->text() == picker->itemText(picker->currentIndex()));
    CHECK(!edit->font().italic());
    CHECK(badge() == nullptr);
    CHECK(edit->toolTip().isEmpty());
  };

  check_plain();
  select(QStringLiteral("Missing"));
  CHECK(MainWindowTestAccess::document(window).active_layer_id() == missing_id);
  check_shows_missing();

  // The bar in both schemes, cropped to the Font field and its neighbors.
  if (auto* bar = window.findChild<QToolBar*>(QStringLiteral("Options")); bar != nullptr) {
    for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
      ColorSchemeRestorer restore(scheme);
      process_events_for(60);
      check_shows_missing();  // a theme switch keeps the styling
      const auto origin = picker->mapTo(bar, QPoint(0, 0));
      const QRect crop(std::max(0, origin.x() - 60), 0, picker->width() + 330,
                       bar->height());
      save_image_artifact(scheme == patchy::ui::ColorSchemePreference::Dark ? "ui_missing_font_bar_dark"
                                                                            : "ui_missing_font_bar_light",
                          bar->grab(crop.intersected(bar->rect())).toImage());
    }
  }

  // No text layer, then a layer in an installed font: plain again.
  select(QStringLiteral("Background"));
  check_plain();
  select(QStringLiteral("Missing"));
  check_shows_missing();
  select(QStringLiteral("Installed"));
  CHECK(MainWindowTestAccess::document(window).active_layer_id() == installed_id);
  check_plain();
  CHECK(edit->text() == installed);

  // A pick from the popup replaces the missing name, even the row the control was parked on.
  select(QStringLiteral("Missing"));
  check_shows_missing();
  const auto parked = picker->row_family();
  picker->showPopup();
  QApplication::processEvents();
  QWidget* popup = nullptr;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QLatin1String(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      popup = widget;
    }
  }
  CHECK(popup != nullptr);
  auto* search = popup == nullptr ? nullptr : popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  CHECK(search != nullptr);
  if (search == nullptr) {
    return;
  }
  QTest::keyClicks(search, parked);
  QApplication::processEvents();
  // The pick applies to the selected layer, whose missing font asks first: continue.
  auto answered = std::make_shared<int>(0);
  answer_missing_font_prompt(true, answered);
  QTest::keyClick(search, Qt::Key_Return);
  process_events_for(400);
  check_plain();
  CHECK(picker->currentFont().family() == parked);
  CHECK(edit->text() == parked);
}

// GitHub issue 669: a missing font's name carries its face ("Museo Sans Rounded 500", how the PSD
// reader names an uninstalled MuseoSansRounded-500). The family field shows the family without the
// face and the style field shows the face, both marked missing, as Photoshop does; the layer keeps
// the whole name and new type still starts Regular in the installed row.
void ui_options_bar_splits_a_missing_font_into_family_and_style() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* layer;
    QString font;
    QString family;
    QString style;  // empty: no face in the name
  };
  // The reporter's font for the screenshots; a made-up name where a host has it.
  const bool has_museo = patchy::ui::available_text_family_match(QStringLiteral("Museo Sans Rounded 500")).has_value();
  const std::vector<Case> cases{
      {"Numeric", has_museo ? QStringLiteral("Brightwell Rounded 500") : QStringLiteral("Museo Sans Rounded 500"),
       has_museo ? QStringLiteral("Brightwell Rounded") : QStringLiteral("Museo Sans Rounded"), QStringLiteral("500")},
      {"Words", QStringLiteral("Brightwell Sans Semi Bold Italic"), QStringLiteral("Brightwell Sans"),
       QStringLiteral("Semi Bold Italic")},
      {"PostScript", QStringLiteral("BrightwellRounded-700"), QStringLiteral("BrightwellRounded"), QStringLiteral("700")},
      {"Plain", QStringLiteral("Brightwell Sans"), QStringLiteral("Brightwell Sans"), QString()},
  };
  auto document = white_document();
  int top = 10;
  for (const auto& entry : cases) {
    if (patchy::ui::available_text_family_match(entry.font).has_value()) {
      std::fprintf(stderr, "  [SKIP] %s is installed here\n", qPrintable(entry.font));
      return;
    }
    document.add_layer(missing_font_text_layer(document, entry.layer, entry.font, top));
    top += 40;
  }
  const auto installed = patchy::ui::default_text_family();
  document.add_layer(missing_font_text_layer(document, "Installed", installed, 180));
  // An installed face-baked family, the way the PSD reader stores Arial-Black on Windows.
  const bool has_arial_black = patchy::ui::available_text_family_match(QStringLiteral("Arial Black")).has_value() ||
                               patchy::ui::available_text_family_style_match(QStringLiteral("Arial Black")).has_value();
  if (has_arial_black) {
    auto face = missing_font_text_layer(document, "Face", QStringLiteral("Arial Black"), 200);
    face.metadata()[patchy::kLayerMetadataTextBold] = "true";
    document.add_layer(std::move(face));
  }

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Missing Font Split"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* picker = window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
  auto* style = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  auto* edit = picker == nullptr ? nullptr : picker->lineEdit();
  CHECK(layer_list != nullptr && picker != nullptr && style != nullptr && edit != nullptr);
  if (layer_list == nullptr || picker == nullptr || style == nullptr || edit == nullptr) {
    return;
  }
  const auto select = [&](const char* name) {
    // Showing a font never edits the layer, so no missing-font prompt may open.
    auto answered = std::make_shared<int>(0);
    answer_missing_font_prompt(false, answered);
    layer_list->setCurrentItem(require_layer_item(*layer_list, QString::fromUtf8(name)));
    QApplication::processEvents();
    CHECK(*answered == 0);
  };
  const auto tip_for = [](const QString& font) {
    return QStringLiteral("Font is missing on this computer: %1").arg(font);
  };
  const auto check_style_plain = [&] {
    CHECK(style->currentIndex() >= 0);
    CHECK(style->placeholderText().isEmpty());
    CHECK(!style->font().italic());
    CHECK(style->toolTip() == QStringLiteral("Font style"));
  };

  check_style_plain();
  for (const auto& entry : cases) {
    select(entry.layer);
    CHECK(picker->missing_family() == entry.font);
    CHECK(picker->currentFont().family() == entry.font);  // the shown text never replaces it
    CHECK(edit->text() == entry.family);
    CHECK(edit->font().italic());
    CHECK(edit->toolTip() == tip_for(entry.font));
    CHECK(edit->findChild<QAction*>(QStringLiteral("textFontMissingBadge")) != nullptr);
    CHECK(style->font().italic());
    CHECK(style->toolTip() == tip_for(entry.font));
    if (entry.style.isEmpty()) {
      CHECK(style->currentIndex() >= 0);  // the Regular row, as before
      CHECK(style->placeholderText().isEmpty());
    } else {
      CHECK(style->currentIndex() == -1);
      CHECK(style->placeholderText() == entry.style);
      CHECK(style->currentData().toString().isEmpty());
    }
    // The layer keeps the font's whole name.
    std::optional<patchy::LayerId> id;
    for (const auto& layer : std::as_const(MainWindowTestAccess::document(window)).layers()) {
      if (layer.name() == entry.layer) {
        id = layer.id();
      }
    }
    CHECK(id.has_value() && layer_font(window, *id) == entry.font);
  }

  // The AFTER shot: the Font and style fields for the numeric weight, in both schemes.
  select("Numeric");
  if (auto* bar = window.findChild<QToolBar*>(QStringLiteral("Options")); bar != nullptr) {
    for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
      ColorSchemeRestorer restore(scheme);
      process_events_for(60);
      CHECK(style->placeholderText() == QStringLiteral("500"));
      CHECK(style->font().italic());
      const auto origin = picker->mapTo(bar, QPoint(0, 0));
      const auto style_origin = style->mapTo(bar, QPoint(0, 0));
      const auto right = style_origin.x() + style->width() + 40;
      const QRect crop(std::max(0, origin.x() - 60), 0, right - std::max(0, origin.x() - 60), bar->height());
      save_image_artifact(scheme == patchy::ui::ColorSchemePreference::Dark ? "ui_missing_font_split_bar_dark"
                                                                            : "ui_missing_font_split_bar_light",
                          bar->grab(crop.intersected(bar->rect())).toImage());
    }
  }

  // An installed layer and no text layer clear both fields' marking.
  select("Installed");
  CHECK(picker->missing_family().isEmpty());
  CHECK(edit->text() == installed);
  check_style_plain();
  select("Numeric");
  CHECK(style->placeholderText() == QStringLiteral("500"));
  select("Background");
  CHECK(picker->missing_family().isEmpty());
  check_style_plain();

  // An installed face-baked family is never marked or split.
  if (has_arial_black) {
    select("Face");
    std::fprintf(stderr, "  installed Arial Black shows '%s' + '%s'\n", qPrintable(edit->text()),
                 qPrintable(style->currentText()));
    CHECK(picker->missing_family().isEmpty());
    check_style_plain();
  }
}

// GitHub issue 442: on Linux under a plain Qt theme (the Flatpak) the application font is Qt's
// generic "Sans Serif". Qt's Linux database lists that name as a family, but it draws in another
// face (DejaVu Sans on the test host); Windows does not list it at all. The first text layer of a
// session took the name and showed the missing-font badge although its text drew in an installed
// face. New type starts in the face the name resolves to, and a layer that stores a listed alias
// is not reported missing.
void ui_first_text_layer_in_a_generic_app_font_has_no_missing_font_badge() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto saved_app_font = QApplication::font();
  struct AppFontRestorer {
    QFont font;
    ~AppFontRestorer() { QApplication::setFont(font); }
  } restorer{saved_app_font};
  const auto generic = QStringLiteral("Sans Serif");
  const bool generic_listed = patchy::ui::available_text_family_match(generic).has_value();

  auto generic_font = saved_app_font;
  generic_font.setFamilies(QStringList{generic});
  QApplication::setFont(generic_font);

  MainWindow window;
  show_window(window);
  window.add_document_session(white_document(), QStringLiteral("Untitled-1"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }

  const auto check_layer = [&] {
    const auto active = MainWindowTestAccess::document(window).active_layer_id();
    CHECK(active.has_value());
    if (!active.has_value()) {
      return;
    }
    const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(*active);
    CHECK(layer != nullptr && patchy::layer_is_text(*layer));
    if (layer == nullptr) {
      return;
    }
    const auto family = layer_font(window, *active);
    CHECK(!family.isEmpty() && family.compare(generic, Qt::CaseInsensitive) != 0);
    CHECK(patchy::ui::available_text_family_match(family).has_value());
    CHECK(patchy::ui::missing_text_families_for_layer(*layer).isEmpty());
    auto* thumbnail = content_thumbnail(*layer_list, QString::fromStdString(layer->name()));
    CHECK(thumbnail != nullptr);
    if (thumbnail != nullptr) {
      CHECK(!thumbnail->toolTip().contains(QStringLiteral("Font is missing on this computer")));
    }
  };

  auto* combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  CHECK(combo != nullptr);
  if (combo == nullptr) {
    return;
  }
  const auto bar_family = combo->currentFont().family();
  // The provisional "Type" layer appears in the panel the moment the tool clicks.
  MainWindowTestAccess::add_text_at(window, QPoint(60, 60));
  QApplication::processEvents();
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  save_widget_artifact("ui_first_text_layer_generic_app_font_session", *layer_list);
  check_layer();
  QTest::keyClicks(editor, QStringLiteral("First"));
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  process_events_for(150);
  save_widget_artifact("ui_first_text_layer_generic_app_font_layers", *layer_list);
  check_layer();
  // The bar started on the installed face the generic name draws in.
  CHECK(bar_family.compare(generic, Qt::CaseInsensitive) != 0);
  CHECK(patchy::ui::available_text_family_match(bar_family).has_value());

  // A layer that already stores the generic name (an older Patchy, an XCF or KRA import): where
  // the database lists the alias it draws in a real face and is not missing; where it does not,
  // the layer still names a font this computer lacks.
  {
    auto scratch = white_document();
    const auto stored = missing_font_text_layer(scratch, "Generic", generic, 40);
    const auto missing = patchy::ui::missing_text_families_for_layer(stored);
    CHECK(generic_listed ? missing.isEmpty() : missing == QStringList{generic});
  }
}

// GitHub issue 177: editing a HIDDEN layer whose font is missing substituted it without the
// prompt a visible layer shows. Both go through the same question now; Cancel leaves the font.
void ui_hidden_missing_font_text_layer_still_warns_before_substitution() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document = white_document();
  const auto hidden_id = document.add_layer(missing_font_text_layer(document, "Hidden", kMissing, 40, false)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Hidden Missing Font"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }

  // Double-click the layer icon, the reported path.
  const auto double_click_icon = [&] {
    click_layer_row_thumbnail(*layer_list, QStringLiteral("Hidden"), QStringLiteral("layerContentThumbnail"));
    auto* thumbnail = content_thumbnail(*layer_list, QStringLiteral("Hidden"));
    CHECK(thumbnail != nullptr);
    if (thumbnail != nullptr) {
      send_double_click(*thumbnail, thumbnail->rect().center());
    }
  };
  auto answered = std::make_shared<int>(0);
  answer_missing_font_prompt(false, answered);
  double_click_icon();
  process_events_for(400);
  CHECK(*answered == 1);
  CHECK(require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  CHECK(layer_font(window, hidden_id) == kMissing);

  // Continue substitutes, exactly as on a visible layer, and the layer stays hidden.
  answer_missing_font_prompt(true, answered);
  double_click_icon();
  process_events_for(400);
  CHECK(*answered == 2);
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor != nullptr) {
    CHECK(editor->property("patchy.documentTextFamily").toString() != kMissing);
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
  }
  CHECK(layer_font(window, hidden_id) == kMissing);
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(hidden_id);
  CHECK(layer != nullptr && !layer->visible());
}

// GitHub issue 178: after Continue on the substitution prompt the session draws the layer in an
// installed face, but the panel kept the missing-font badge until the commit. It goes as the
// session opens, and an Escape (which keeps the missing font) brings it back.
void ui_missing_font_badge_clears_when_the_substitution_is_accepted() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document = white_document();
  const auto id = document.add_layer(missing_font_text_layer(document, "Badge", kMissing, 40)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Badge"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto* before = content_thumbnail(*layer_list, QStringLiteral("Badge"));
  CHECK(before != nullptr);
  if (before == nullptr) {
    return;
  }
  CHECK(before->toolTip().contains(QStringLiteral("Font is missing on this computer")));
  const auto badged = before->pixmap().toImage();
  save_widget_artifact("ui_missing_font_badge_before_session", *layer_list);

  auto answered = std::make_shared<int>(0);
  answer_missing_font_prompt(true, answered);
  MainWindowTestAccess::edit_text_layer(window, id);
  process_events_for(300);
  CHECK(*answered == 1);
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  auto* during = content_thumbnail(*layer_list, QStringLiteral("Badge"));
  CHECK(during != nullptr);
  if (during != nullptr) {
    CHECK(!during->toolTip().contains(QStringLiteral("Font is missing on this computer")));
    CHECK(during->pixmap().toImage() != badged);
  }
  save_widget_artifact("ui_missing_font_badge_during_session", *layer_list);

  if (editor != nullptr) {
    send_key(*editor, Qt::Key_Escape);
  }
  process_events_for(150);
  CHECK(layer_font(window, id) == kMissing);
  auto* after = content_thumbnail(*layer_list, QStringLiteral("Badge"));
  CHECK(after != nullptr);
  if (after != nullptr) {
    CHECK(after->toolTip().contains(QStringLiteral("Font is missing on this computer")));
    CHECK(after->pixmap().toImage() == badged);
  }
}

// GitHub issue 169: Type > Resolve Missing Fonts lists every missing family once and replaces
// the chosen ones in every layer that uses them (hidden and grouped layers too) as one undo
// step. A family left unchecked keeps its name. The replacement reaches TySh and Txt2 on save.
void ui_resolve_missing_fonts_replaces_the_font_in_every_layer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  // The shipped default, so the saved dialog image shows what a user sees.
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const ReplacementMemoryReset memory;  // the pick below is remembered (issue 692)
  const auto replacement = patchy::test::visual_test_font().family();
  CHECK(QFontDatabase::families().contains(replacement));
  auto document = white_document();
  const auto top_id = document.add_layer(missing_font_text_layer(document, "Top", kMissing, 20)).id();
  const auto hidden_id = document.add_layer(missing_font_text_layer(document, "Hidden", kMissing, 70, false)).id();
  const auto other_id = document.add_layer(missing_font_text_layer(document, "Other", kOtherMissing, 120)).id();
  patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
  auto child = missing_font_text_layer(document, "Grouped", kMissing, 170);
  const auto grouped_id = child.id();
  group.add_child(std::move(child));
  document.add_layer(std::move(group));

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Resolve"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [replacement](QDialog& dialog) {
        const auto missing_row = missing_font_row(dialog, kMissing);
        const auto other_row = missing_font_row(dialog, kOtherMissing);
        CHECK(missing_row >= 0 && other_row >= 0 && missing_row != other_row);
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingFontName2")) == nullptr);
        auto* resolve = dialog.findChild<QPushButton*>(QStringLiteral("missingFontsResolveButton"));
        CHECK(resolve != nullptr);
        // Every row starts ticked with its picker enabled, and the button reads "Resolve Fonts"
        // (issue 463 follow-up).
        CHECK(resolve != nullptr && resolve->isEnabled() && resolve->text() == QStringLiteral("Resolve Fonts"));
        // One divider line between the two rows, no "Not installed." prefix on the details, and
        // the "Don't show" label names the way back.
        CHECK(dialog.findChildren<QFrame*>(QStringLiteral("missingFontsRowDivider")).size() == 1);
        const auto details = dialog.findChildren<QLabel*>(QStringLiteral("missingFontDetail"));
        CHECK(details.size() == 2);
        for (const auto* detail : details) {
          CHECK(detail->text().startsWith(QStringLiteral("Used in ")));
        }
        auto* intro = dialog.findChild<QLabel*>(QStringLiteral("missingFontsIntroLabel"));
        CHECK(intro != nullptr && intro->text().contains(QStringLiteral("missing on this computer")));
        auto* dont_show = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontsDontShowCheck"));
        CHECK(dont_show != nullptr && dont_show->text().contains(QStringLiteral("Preferences > Application")));
        auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(missing_row));
        auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(
            QStringLiteral("missingFontReplacementCombo%1").arg(missing_row));
        CHECK(check != nullptr && picker != nullptr);
        if (check == nullptr || picker == nullptr || resolve == nullptr) {
          dialog.reject();
          return;
        }
        auto* other_check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(other_row));
        CHECK(other_check != nullptr);
        if (other_check == nullptr) {
          dialog.reject();
          return;
        }
        CHECK(check->isChecked() && other_check->isChecked() && picker->isEnabled());
        save_widget_artifact("ui_resolve_missing_fonts_dialog_default", dialog);
        // With no row ticked there is nothing to resolve: the button is disabled (Cancel keeps
        // every font) and the pickers go gray.
        check->setChecked(false);
        other_check->setChecked(false);
        CHECK(!picker->isEnabled() && !resolve->isEnabled() && resolve->text() == QStringLiteral("Resolve Fonts"));
        save_widget_artifact("ui_resolve_missing_fonts_dialog_none_ticked", dialog);
        // One ticked row enables it again; the unticked family keeps its name.
        check->setChecked(true);
        CHECK(picker->isEnabled() && resolve->isEnabled());
        picker->setCurrentFont(QFont(replacement));
        save_widget_artifact("ui_resolve_missing_fonts_dialog", dialog);
        resolve->click();
      },
      seen);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  const auto depth_before = MainWindowTestAccess::active_session_undo_depth(window);
  action->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 1);

  for (const auto id : {top_id, hidden_id, grouped_id}) {
    CHECK(layer_font(window, id) == replacement);
  }
  CHECK(layer_font(window, other_id) == kOtherMissing);
  save_widget_artifact("ui_resolve_missing_fonts_after", window);
  const auto* hidden = std::as_const(MainWindowTestAccess::document(window)).find_layer(hidden_id);
  CHECK(hidden != nullptr && !hidden->visible());
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list != nullptr) {
    auto* top = content_thumbnail(*layer_list, QStringLiteral("Top"));
    CHECK(top != nullptr && !top->toolTip().contains(QStringLiteral("Font is missing on this computer")));
    auto* other = content_thumbnail(*layer_list, QStringLiteral("Other"));
    CHECK(other != nullptr && other->toolTip().contains(QStringLiteral("Font is missing on this computer")));
  }

  // Saved: the TySh of each resolved layer and the document's Txt2 name the replacement and no
  // longer the missing family.
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  const auto reopened = patchy::psd::DocumentIo::read(bytes);
  const auto replacement_stem = replacement.left(5);
  std::function<void(const std::vector<patchy::Layer>&)> check_layers = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      check_layers(layer.children());
      if (layer.name() != "Top" && layer.name() != "Hidden" && layer.name() != "Grouped") {
        continue;
      }
      const auto& blocks = layer.unknown_psd_blocks();
      CHECK(std::ranges::any_of(blocks, [&](const auto& block) {
        return block.key == "TySh" && payload_names(block, replacement_stem) && !payload_names(block, kMissing);
      }));
    }
  };
  check_layers(reopened.layers());
  const auto& globals = reopened.metadata().unknown_psd_resources;
  const auto txt2 = std::ranges::find_if(globals, [](const auto& block) { return block.key == "Txt2"; });
  CHECK(txt2 != globals.end());
  if (txt2 != globals.end()) {
    CHECK(payload_names(*txt2, replacement_stem));
    CHECK(!payload_names(*txt2, kMissing));
  }

  // One undo step puts every replaced layer back on the missing family.
  MainWindowTestAccess::undo(window);
  process_events_for(100);
  for (const auto id : {top_id, hidden_id, grouped_id}) {
    CHECK(layer_font(window, id) == kMissing);
  }
}

QString layer_raster_status(MainWindow& window, patchy::LayerId id) {
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  if (layer == nullptr) {
    return {};
  }
  const auto found = layer->metadata().find(patchy::kLayerMetadataTextRasterStatus);
  return found == layer->metadata().end() ? QString() : QString::fromStdString(found->second);
}

bool layer_has_font_problems(MainWindow& window, patchy::LayerId id) {
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  if (layer == nullptr) {
    return true;
  }
  const auto problems = patchy::ui::text_font_problems_for_layer(*layer);
  return !problems.not_installed.isEmpty() || !problems.no_glyphs.isEmpty();
}

QString status_message(MainWindow& window) {
  auto* bar = window.findChild<QStatusBar*>();
  return bar != nullptr ? bar->currentMessage() : QString();
}

void trigger_type_action(MainWindow& window, const char* object_name) {
  auto* action = window.findChild<QAction*>(QLatin1String(object_name));
  CHECK(action != nullptr);
  if (action != nullptr) {
    CHECK(action->isEnabled() && action->shortcut().isEmpty());
    action->trigger();
  }
  // The Type menu commands commit their layers synchronously; what follows is the repaint.
  process_events_for(5);
  auto* canvas = require_canvas(window);
  (void)process_events_until([canvas] { return canvas == nullptr || canvas->render_settled(); }, 1000);
}

// GitHub issue 816: what the Type tool's controls show, by object name: the options bar's, and
// those of the Character and Paragraph panels while they are open.
std::map<QString, QString> type_tool_controls(MainWindow& window) {
  std::map<QString, QString> shown;
  for (auto* widget : window.findChildren<QWidget*>()) {
    const auto name = widget->objectName();
    if (!name.startsWith(QStringLiteral("text")) || name.startsWith(QStringLiteral("textFontPicker"))) {
      continue;
    }
    QString value;
    if (const auto* fonts = qobject_cast<patchy::ui::FontPickerCombo*>(widget); fonts != nullptr) {
      value = fonts->currentFont().family() + QStringLiteral(" | ") + fonts->row_family() + QStringLiteral(" | ") +
              fonts->missing_family();
    } else if (const auto* list = qobject_cast<QComboBox*>(widget); list != nullptr) {
      value = list->currentText() + QStringLiteral(" | ") + list->placeholderText();
    } else if (const auto* spin = qobject_cast<QAbstractSpinBox*>(widget); spin != nullptr) {
      value = spin->text();
    } else if (const auto* button = qobject_cast<QAbstractButton*>(widget); button != nullptr) {
      value = button->isChecked() ? QStringLiteral("on") : QStringLiteral("off");
    } else {
      continue;
    }
    shown[name] = value + (widget->isEnabled() ? QString() : QStringLiteral(" (disabled)")) + QStringLiteral(" [") +
                  widget->toolTip() + QLatin1Char(']');
  }
  return shown;
}

// Names every control that shows something else than before, so a failure says which one.
bool same_type_tool_controls(const std::map<QString, QString>& before, const std::map<QString, QString>& after,
                             const char* step) {
  bool same = before.size() == after.size();
  for (const auto& [name, value] : before) {
    const auto found = after.find(name);
    if (found == after.end() || found->second != value) {
      same = false;
      std::fprintf(stderr, "%s: %s was %s, now %s\n", step, name.toUtf8().constData(), value.toUtf8().constData(),
                   found == after.end() ? "gone" : found->second.toUtf8().constData());
    }
  }
  return same;
}

struct TypeBarControls {
  patchy::ui::FontPickerCombo* font{nullptr};
  QComboBox* style{nullptr};
  QDoubleSpinBox* size{nullptr};
  QPushButton* vertical{nullptr};

  explicit TypeBarControls(MainWindow& window)
      : font(window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"))),
        style(window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"))),
        size(window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"))),
        vertical(window.findChild<QPushButton*>(QStringLiteral("textOrientationButton"))) {
    CHECK(font != nullptr && style != nullptr && size != nullptr && vertical != nullptr);
  }

  // An installed family and a size in document pixels, with no missing-font mark.
  [[nodiscard]] bool shows(MainWindow& window, const QString& family, int pixels) const {
    const auto shown_pixels = patchy::ui::text_points_to_pixels(size->value(), MainWindowTestAccess::document(window));
    const bool ok = font->currentFont().family() == family && font->row_family() == family &&
                    font->missing_family().isEmpty() && shown_pixels == pixels;
    if (!ok) {
      std::fprintf(stderr, "the bar shows %s (row %s, missing %s) %d px, expected %s %d px\n",
                   font->currentFont().family().toUtf8().constData(), font->row_family().toUtf8().constData(),
                   font->missing_family().toUtf8().constData(), shown_pixels, family.toUtf8().constData(), pixels);
    }
    return ok;
  }

  // The user's settings for new text: nothing a text layer of these tests has.
  void choose(MainWindow& window, const QString& family, double points) const {
    font->setCurrentFont(QFont(family));
    QApplication::processEvents();
    CHECK(style->findData(QStringLiteral("Bold")) >= 0);
    style->setCurrentIndex(style->findData(QStringLiteral("Bold")));
    size->setValue(points);
    require_action(window, "typeAntiAliasSharpAction")->trigger();
    vertical->click();
    QApplication::processEvents();
    CHECK(vertical->isChecked());
  }
};

patchy::Layer sized_text_layer(patchy::Document& document, const std::string& name, const QString& family, int top,
                               int pixels) {
  auto layer = missing_font_text_layer(document, name, family, top);
  layer.metadata()[patchy::kLayerMetadataTextSize] = std::to_string(pixels);
  layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = std::to_string(patchy::kTextAntiAliasNone);
  return layer;
}

void select_named_layer(MainWindow& window, const QString& name) {
  auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(list != nullptr);
  list->setCurrentItem(require_layer_item(*list, name), QItemSelectionModel::ClearAndSelect);
  QApplication::processEvents();
}

// Resolves `families` in `replacement` through the dialog and leaves every other row unticked.
void resolve_fonts_in_dialog(MainWindow& window, const QStringList& families, const QString& replacement) {
  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [families, replacement](QDialog& dialog) {
        QPushButton* resolve = nullptr;
        for (const auto& family : {kMissing, kOtherMissing}) {
          if (missing_font_row(dialog, family) < 0) {
            continue;
          }
          const auto row = missing_font_row_widgets(dialog, family);
          CHECK(row.check != nullptr && row.picker != nullptr && row.resolve != nullptr);
          row.check->setChecked(families.contains(family));
          if (families.contains(family)) {
            row.picker->setCurrentFont(QFont(replacement));
          }
          resolve = row.resolve;
        }
        CHECK(resolve != nullptr && resolve->isEnabled());
        resolve->click();
      },
      seen);
  require_action(window, "typeResolveMissingFontsAction")->trigger();
  process_events_for(100);
  CHECK(*seen == 1);
}

// Types `text` at a point with no text layer under it, commits it and returns the new layer.
patchy::LayerId type_new_text(MainWindow& window, QPoint point, const QString& text) {
  MainWindowTestAccess::add_text_at(window, point);
  QApplication::processEvents();
  auto& canvas = *require_canvas(window);
  auto* editor = canvas.findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(!editor->property("patchy.editingLayerId").isValid());
  editor->selectAll();
  editor->insertPlainText(text);
  send_key(*editor, Qt::Key_Return, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(wait_for_text_editor_closed(canvas, 1000));
  const auto id = MainWindowTestAccess::document(window).active_layer_id();
  CHECK(id.has_value());
  return *id;
}

std::string text_layer_metadata(MainWindow& window, patchy::LayerId id, const char* key) {
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(layer != nullptr);
  const auto found = layer->metadata().find(key);
  return found == layer->metadata().end() ? std::string() : found->second;
}

// The settings these tests change besides the font pair cleanup_after_visual_test clears.
struct TypeOptionsReset {
  SettingsValueRestorer dialog{QStringLiteral("imports/showMissingFontsDialog")};
  SettingsValueRestorer smoothing{QStringLiteral("tools/textSmoothing")};
  ReplacementMemoryReset memory;
};

// GitHub issue 816: Resolve Missing Fonts opens every text layer in a hidden session, and the
// options bar kept the last one's font, style and size when no text layer was selected. Now the bar
// keeps the user's values, new text starts in them, and the font stored for the next launch stays.
void ui_resolve_missing_fonts_keeps_the_type_tools_font_and_size() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const TypeOptionsReset reset;
  const auto families = latin_text_families();
  CHECK(!families.isEmpty());
  const auto picked = families.front();
  const auto replacement = families.size() > 1 ? families.at(1) : picked;
  constexpr double kPoints = 37.0;

  auto document = white_document();
  const auto top_id = document.add_layer(sized_text_layer(document, "Top", kMissing, 20, 18)).id();
  const auto other_id = document.add_layer(sized_text_layer(document, "Other", kOtherMissing, 90, 61)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Stamp"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  select_named_layer(window, QStringLiteral("Background"));
  const TypeBarControls bar(window);
  bar.choose(window, picked, kPoints);
  const auto pixels = patchy::ui::text_points_to_pixels(kPoints, MainWindowTestAccess::document(window));
  CHECK(bar.shows(window, picked, pixels));

  // The font kept for the next launch (GitHub issue 884) is neither the bar's nor the replacement.
  auto settings = patchy::ui::app_settings();
  settings.setValue(QStringLiteral("tools/textFontFamily"), QStringLiteral("Stored Family"));
  settings.setValue(QStringLiteral("tools/textFontStyle"), QStringLiteral("Stored Style"));
  settings.sync();
  const auto before = type_tool_controls(window);
  const auto* background = &std::as_const(MainWindowTestAccess::document(window)).layers().front();
  CHECK(background->name() == "Background");
  const auto background_id = background->id();
  const auto render_revision = background->render_revision();
  const auto content_revision = background->content_revision();
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto rebuilds = MainWindowTestAccess::layer_list_rebuild_count(window);
  const auto replaced = MainWindowTestAccess::layer_row_replace_count(window);

  resolve_fonts_in_dialog(window, {kMissing, kOtherMissing}, replacement);
  save_widget_artifact("ui_resolve_missing_fonts_keeps_the_type_tools_font", window);
  CHECK(layer_font(window, top_id) == replacement && layer_font(window, other_id) == replacement);
  CHECK(MainWindowTestAccess::document(window).active_layer_id() == background_id);
  CHECK(same_type_tool_controls(before, type_tool_controls(window), "Resolve Missing Fonts"));
  CHECK(bar.shows(window, picked, pixels));
  // One undo step, one refresh of the two rows, and the selected layer is as it was.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(MainWindowTestAccess::layer_list_rebuild_count(window) == rebuilds);
  CHECK(MainWindowTestAccess::layer_row_replace_count(window) == replaced + 2U);
  background = std::as_const(MainWindowTestAccess::document(window)).find_layer(background_id);
  CHECK(background != nullptr && background->render_revision() == render_revision &&
        background->content_revision() == content_revision);
  settings.sync();
  CHECK(settings.value(QStringLiteral("tools/textFontFamily")).toString() == QStringLiteral("Stored Family"));
  CHECK(settings.value(QStringLiteral("tools/textFontStyle")).toString() == QStringLiteral("Stored Style"));
  CHECK(settings.value(QStringLiteral("tools/textSmoothing")).toInt() == patchy::kTextAntiAliasSharp);

  // New text, here and in another document, starts with the values the bar kept. The Vertical
  // toggle the user armed was not spent on the pass either.
  const auto check_new_text = [&](const char* where) {
    const auto id = type_new_text(window, QPoint(250, 200), QStringLiteral("New"));
    std::fprintf(stderr, "new text %s: %s %s px\n", where, layer_font(window, id).toUtf8().constData(),
                 text_layer_metadata(window, id, patchy::kLayerMetadataTextSize).c_str());
    CHECK(layer_font(window, id) == picked);
    CHECK(text_layer_metadata(window, id, patchy::kLayerMetadataTextSize) == std::to_string(pixels));
    CHECK(text_layer_metadata(window, id, patchy::kLayerMetadataTextAntiAlias) ==
          std::to_string(patchy::kTextAntiAliasSharp));
    CHECK(bar.style->currentData().toString() == QStringLiteral("Bold"));
    return id;
  };
  const auto vertical_id = check_new_text("in the same document");
  CHECK(text_layer_metadata(window, vertical_id, patchy::kLayerMetadataTextOrientation) ==
        patchy::kTextOrientationVertical);
  window.add_document_session(white_document(), QStringLiteral("Another"));
  QApplication::processEvents();
  static_cast<void>(check_new_text("in another document"));
}

// GitHub issue 816: every pass over text layers in hidden sessions (Replace All Missing Fonts,
// Update All Text Layers, Find and Replace Text) leaves the options bar and the open Character and
// Paragraph panels as they were while no text layer is selected, with one or several layers
// selected, and also when a second run finds nothing left to change.
void ui_text_layer_passes_keep_the_type_options_without_a_text_layer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto families = latin_text_families();
  CHECK(!families.isEmpty());
  const auto picked = families.front();
  const auto installed = families.size() > 1 ? families.at(1) : picked;
  enum class Pass { ReplaceFonts, UpdateAll, ReplaceText };
  const std::vector<std::pair<Pass, const char*>> passes = {{Pass::ReplaceFonts, "Replace All Missing Fonts"},
                                                            {Pass::UpdateAll, "Update All Text Layers"},
                                                            {Pass::ReplaceText, "Find and Replace Text"}};
  // Every pass runs before the verdict, so one run on a broken build names them all.
  QStringList leaks;
  for (const auto& [pass, name] : passes) {
    const TypeOptionsReset reset;
    auto document = white_document();
    document.add_pixel_layer("Second", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
    const auto missing_id = document.add_layer(sized_text_layer(document, "Missing", kMissing, 20, 18)).id();
    const auto mine_id = document.add_layer(sized_text_layer(document, "Mine", installed, 70, 52)).id();
    const auto last_id = document.add_layer(sized_text_layer(document, "Last mine", installed, 150, 29)).id();
    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QString::fromLatin1(name));
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const TypeBarControls bar(window);

    const auto run = [&, pass = pass] {
      switch (pass) {
        case Pass::ReplaceFonts:
          trigger_type_action(window, "typeReplaceAllMissingFontsAction");
          break;
        case Pass::UpdateAll:
          trigger_type_action(window, "typeUpdateAllTextLayersAction");
          break;
        case Pass::ReplaceText:
          static_cast<void>(MainWindowTestAccess::replace_text(window, QStringLiteral("mine"), QStringLiteral("yours"),
                                                               {mine_id, last_id}));
          break;
      }
      QApplication::processEvents();
    };
    const auto check_runs = [&, pass = pass, name = name] {
      // The panels last showed this layer; with no text layer selected they keep its values, off.
      select_named_layer(window, QStringLiteral("Mine"));
      const auto& layers = std::as_const(MainWindowTestAccess::document(window)).layers();
      const auto background_id = layers.at(0).id();
      const auto second_id = layers.at(1).id();
      CHECK(layers.at(0).name() == "Background" && layers.at(1).name() == "Second");
      select_named_layer(window, QStringLiteral("Background"));
      bar.choose(window, picked, 37.0);
      const auto before = type_tool_controls(window);
      CHECK(before.contains(QStringLiteral("textCharacterLeadingSpin")) &&
            before.contains(QStringLiteral("textCharacterAntiAliasCombo")) &&
            before.contains(QStringLiteral("textParagraphSpaceAfterSpin")));
      run();
      if (!same_type_tool_controls(before, type_tool_controls(window), name)) {
        leaks << QString::fromLatin1(name);
      }
      if (pass == Pass::ReplaceFonts) {
        CHECK(!layer_has_font_problems(window, missing_id));
      } else if (pass == Pass::UpdateAll) {
        CHECK(layer_raster_status(window, mine_id) == QStringLiteral("patchy_raster"));
      } else {
        CHECK(text_layer_metadata(window, last_id, patchy::kLayerMetadataText) == "Last yours");
      }
      // Two selected layers, neither of them text, then a run with nothing left to change.
      MainWindowTestAccess::undo(window);
      QApplication::processEvents();
      MainWindowTestAccess::select_layers(window, {background_id, second_id}, second_id);
      QApplication::processEvents();
      const auto several = type_tool_controls(window);
      for (const auto* step : {"with several layers selected", "once more"}) {
        run();
        if (!same_type_tool_controls(several, type_tool_controls(window), step)) {
          leaks << QString::fromLatin1(name) + QLatin1Char(' ') + QString::fromLatin1(step);
        }
        CHECK(MainWindowTestAccess::document(window).active_layer_id() == second_id);
      }
    };

    // Each panel runs its own event loop until it closes, so a timer carries on inside it.
    bool ran = false;
    const auto with_panel = [&window](const char* button_name, const char* dialog_name,
                                      const std::function<void()>& inside) {
      QTimer::singleShot(0, &window, guarded([dialog_name, inside] {
        auto* dialog = find_top_level_dialog(QLatin1String(dialog_name));
        CHECK(dialog != nullptr);
        inside();
        dialog->reject();
      }));
      auto* button = window.findChild<QPushButton*>(QLatin1String(button_name));
      CHECK(button != nullptr && button->isEnabled());
      button->click();
    };
    with_panel("textCharacterButton", "textCharacterDialog", [&] {
      with_panel("textParagraphButton", "textParagraphDialog", [&] {
        check_runs();
        ran = true;
      });
    });
    QApplication::processEvents();
    CHECK(ran);
  }
  if (!leaks.isEmpty()) {
    std::fprintf(stderr, "changed the Type options: %s\n", leaks.join(QStringLiteral(", ")).toUtf8().constData());
  }
  CHECK(leaks.isEmpty());
}

// GitHub issue 816: with a text layer selected the bar follows that layer after the pass: its new
// font when the pass replaced it, its own values when the pass only touched other layers, and the
// missing-font mark when its font was left alone. Without the layer that was active, the last
// layer of the pass stays active and the bar shows it.
void ui_resolve_missing_fonts_shows_the_selected_text_layer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto families = latin_text_families();
  CHECK(!families.isEmpty());
  const auto replacement = families.front();
  const auto installed = families.size() > 1 ? families.at(1) : replacement;
  const TypeOptionsReset reset;
  auto document = white_document();
  const auto mine_id = document.add_layer(sized_text_layer(document, "Mine", installed, 10, 52)).id();
  const auto top_id = document.add_layer(sized_text_layer(document, "Top", kMissing, 80, 18)).id();
  const auto other_id = document.add_layer(sized_text_layer(document, "Other", kOtherMissing, 130, 33)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Selected"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const TypeBarControls bar(window);
  const auto background_id = std::as_const(MainWindowTestAccess::document(window)).layers().front().id();
  const auto undo = [&] {
    MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    CHECK(layer_font(window, top_id) == kMissing && layer_font(window, other_id) == kOtherMissing);
  };

  // The selected layer's font is replaced.
  select_named_layer(window, QStringLiteral("Top"));
  CHECK(bar.font->missing_family() == kMissing);
  resolve_fonts_in_dialog(window, {kMissing, kOtherMissing}, replacement);
  CHECK(layer_font(window, top_id) == replacement);
  CHECK(bar.shows(window, replacement, 18));
  undo();

  // The selected layer has an installed font: only other layers change.
  select_named_layer(window, QStringLiteral("Mine"));
  CHECK(bar.shows(window, installed, 52));
  const auto mine = type_tool_controls(window);
  resolve_fonts_in_dialog(window, {kMissing, kOtherMissing}, replacement);
  CHECK(same_type_tool_controls(mine, type_tool_controls(window), "another layer's font replaced"));
  undo();

  // The same with that layer selected along with a plain one that is active.
  MainWindowTestAccess::select_layers(window, {background_id, mine_id}, background_id);
  QApplication::processEvents();
  CHECK(bar.shows(window, installed, 52));
  resolve_fonts_in_dialog(window, {kMissing, kOtherMissing}, replacement);
  CHECK(MainWindowTestAccess::document(window).active_layer_id() == background_id);
  CHECK(bar.shows(window, installed, 52));
  undo();

  // The selected layer's own missing font was left unticked: still named, still marked.
  select_named_layer(window, QStringLiteral("Other"));
  CHECK(bar.font->missing_family() == kOtherMissing);
  const auto unticked = type_tool_controls(window);
  resolve_fonts_in_dialog(window, {kMissing}, replacement);
  CHECK(layer_font(window, top_id) == replacement && layer_font(window, other_id) == kOtherMissing);
  CHECK(bar.font->missing_family() == kOtherMissing);
  CHECK(same_type_tool_controls(unticked, type_tool_controls(window), "the selected layer's font left alone"));
  undo();

  // No active layer to go back to.
  select_named_layer(window, QStringLiteral("Background"));
  MainWindowTestAccess::document(window).clear_active_layer();
  resolve_fonts_in_dialog(window, {kOtherMissing}, replacement);
  CHECK(MainWindowTestAccess::document(window).active_layer_id() == other_id);
  CHECK(bar.shows(window, replacement, 33));
}

// GitHub issue 686: Type > Update All Text Layers commits every text layer whose fonts are
// installed (hidden and grouped ones too) as one undo step, so imported layers stop showing the
// saved raster; layers with a missing font and locked layers are left alone and counted.
void ui_update_all_text_layers_rerenders_installed_font_layers() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto installed = patchy::test::visual_test_font().family();
  auto document = white_document();
  const auto top_id = document.add_layer(missing_font_text_layer(document, "Top", installed, 20)).id();
  const auto hidden_id = document.add_layer(missing_font_text_layer(document, "Hidden", installed, 60, false)).id();
  const auto missing_id = document.add_layer(missing_font_text_layer(document, "Missing", kMissing, 100)).id();
  auto locked = missing_font_text_layer(document, "Locked", installed, 140);
  locked.set_lock_flags(patchy::kLayerLockAll);
  const auto locked_id = document.add_layer(std::move(locked)).id();
  patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
  auto child = missing_font_text_layer(document, "Grouped", installed, 180);
  const auto grouped_id = child.id();
  group.add_child(std::move(child));
  document.add_layer(std::move(group));

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Update All"));
  QApplication::processEvents();
  for (const auto id : {top_id, hidden_id, missing_id, locked_id, grouped_id}) {
    CHECK(layer_raster_status(window, id) == QStringLiteral("psd_raster_preview"));
  }

  const auto depth_before = MainWindowTestAccess::active_session_undo_depth(window);
  trigger_type_action(window, "typeUpdateAllTextLayersAction");
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 1);
  for (const auto id : {top_id, hidden_id, grouped_id}) {
    CHECK(layer_raster_status(window, id) == QStringLiteral("patchy_raster"));
    CHECK(layer_font(window, id) == installed);
  }
  const auto* hidden = std::as_const(MainWindowTestAccess::document(window)).find_layer(hidden_id);
  CHECK(hidden != nullptr && !hidden->visible());
  CHECK(layer_raster_status(window, missing_id) == QStringLiteral("psd_raster_preview"));
  CHECK(layer_font(window, missing_id) == kMissing);
  CHECK(layer_raster_status(window, locked_id) == QStringLiteral("psd_raster_preview"));
  const auto message = status_message(window);
  std::fprintf(stderr, "update all: %s\n", message.toUtf8().constData());
  CHECK(message.contains(QStringLiteral("missing fonts")) && message.contains(QStringLiteral("locked")));

  // The next save writes Patchy's own TySh for the updated layers.
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  const auto reopened = patchy::psd::DocumentIo::read(bytes);
  int written = 0;
  std::function<void(const std::vector<patchy::Layer>&)> check_layers = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      check_layers(layer.children());
      if (layer.name() == "Top" || layer.name() == "Hidden" || layer.name() == "Grouped") {
        written += std::ranges::any_of(layer.unknown_psd_blocks(),
                                       [](const auto& block) { return block.key == "TySh"; })
                       ? 1
                       : 0;
      }
    }
  };
  check_layers(reopened.layers());
  CHECK(written == 3);

  MainWindowTestAccess::undo(window);
  process_events_for(100);
  for (const auto id : {top_id, hidden_id, grouped_id}) {
    CHECK(layer_raster_status(window, id) == QStringLiteral("psd_raster_preview"));
  }

  // No text layers: nothing happens and the status bar says so.
  MainWindow empty;
  show_window(empty);
  empty.add_document_session(white_document(), QStringLiteral("No Text"));
  QApplication::processEvents();
  const auto empty_depth = MainWindowTestAccess::active_session_undo_depth(empty);
  trigger_type_action(empty, "typeUpdateAllTextLayersAction");
  CHECK(MainWindowTestAccess::active_session_undo_depth(empty) == empty_depth);
  CHECK(status_message(empty) == QStringLiteral("This document has no text layers"));
}

// GitHub issue 686 follow-up: Update All Text Layers refreshes the Layers panel once for the
// whole pass, however many layers it commits. A rebuild per commit cost O(layers) each, and the
// rows it replaced could not be deleted until the command returned, so a 144-layer file took
// minutes. The count is the same for 12 layers and for 24, a pass over a few layers refreshes
// only their rows (GitHub issue 804), and the result is one undo step.
void ui_update_all_text_layers_refreshes_the_layers_panel_once() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto installed = patchy::test::visual_test_font().family();
  // Rebuilds of the whole panel, and rows rebuilt in place, for a document of `layers` text layers.
  const auto refreshes_for = [&installed](int layers) -> std::pair<std::uint64_t, std::uint64_t> {
    auto document = white_document();
    std::vector<patchy::LayerId> ids;
    for (int index = 0; index < layers; ++index) {
      ids.push_back(document.add_layer(missing_font_text_layer(document, "Text " + std::to_string(index), installed,
                                                               4 + index * 18))
                        .id());
    }
    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Update All Once"));
    QApplication::processEvents();
    const auto depth_before = MainWindowTestAccess::active_session_undo_depth(window);
    const auto rebuilds_before = MainWindowTestAccess::layer_list_rebuild_count(window);
    const auto replaced_before = MainWindowTestAccess::layer_row_replace_count(window);
    trigger_type_action(window, "typeUpdateAllTextLayersAction");
    const auto rebuilds = MainWindowTestAccess::layer_list_rebuild_count(window) - rebuilds_before;
    const auto replaced = MainWindowTestAccess::layer_row_replace_count(window) - replaced_before;
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 1);
    for (const auto id : ids) {
      CHECK(layer_raster_status(window, id) == QStringLiteral("patchy_raster"));
    }
    CHECK(status_message(window).contains(QString::number(layers)));
    return {rebuilds, replaced};
  };
  const auto six = refreshes_for(6);
  const auto twelve = refreshes_for(12);
  const auto twenty_four = refreshes_for(24);
  std::fprintf(stderr, "Layers panel rebuilds and rows in place: %llu and %llu for 6 layers, %llu and %llu for 12, "
                       "%llu and %llu for 24\n",
               static_cast<unsigned long long>(six.first), static_cast<unsigned long long>(six.second),
               static_cast<unsigned long long>(twelve.first), static_cast<unsigned long long>(twelve.second),
               static_cast<unsigned long long>(twenty_four.first), static_cast<unsigned long long>(twenty_four.second));
  // A few layers: their rows in place and no rebuild (GitHub issue 804). More: exactly one
  // rebuild, whatever the count (it was two before #804, one per commit before #686).
  CHECK(six.first == 0U && six.second == 6U);
  CHECK(twelve.first == 1U && twelve.second == 0U);
  CHECK(twenty_four.first == 1U && twenty_four.second == 0U);
}

// The scripted form (layer.rerenderText, one call per layer, as Testy runs it) rebuilds the panel
// a fixed number of times per call: the call's own session no longer rebuilds it on activation,
// entry and commit, and the rows it retires are deleted at once instead of piling up for the
// whole run, which made every later call slower than the one before (GitHub issue 686).
void ui_script_rerender_text_rebuilds_the_layers_panel_a_fixed_number_of_times_per_call() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto installed = patchy::test::visual_test_font().family();
  const auto rebuilds_for = [&installed](int layers) -> std::optional<std::uint64_t> {
    auto document = white_document();
    std::vector<patchy::LayerId> ids;
    for (int index = 0; index < layers; ++index) {
      ids.push_back(document.add_layer(missing_font_text_layer(document, "Text " + std::to_string(index), installed,
                                                               4 + index * 18))
                        .id());
    }
    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Rerender Calls"));
    QApplication::processEvents();
    const auto rebuilds_before = MainWindowTestAccess::layer_list_rebuild_count(window);
    auto& host = window.script_engine_host();
    patchy::ui::ScriptEngineHost::RunOptions options;
    options.name = QStringLiteral("rerender-every-text-layer");
    options.unattended = true;
    CHECK(host.run_source(
        QStringLiteral("for (const layer of app.activeDocument.layers) { if (layer.isText) layer.rerenderText(); }"),
        std::move(options)));
    for (int waited = 0; host.run_active() && waited < 30000; waited += 20) {
      process_events_for(20);
    }
    CHECK(!host.run_active());
    process_events_for(100);
    for (const auto id : ids) {
      CHECK(layer_raster_status(window, id) == QStringLiteral("patchy_raster"));
    }
    return MainWindowTestAccess::layer_list_rebuild_count(window) - rebuilds_before;
  };
  const auto four = rebuilds_for(4);
  const auto eight = rebuilds_for(8);
  CHECK(four.has_value() && eight.has_value());
  if (!four.has_value() || !eight.has_value()) {
    return;
  }
  std::fprintf(stderr, "Layers panel rebuilds: %llu for 4 calls, %llu for 8\n",
               static_cast<unsigned long long>(*four), static_cast<unsigned long long>(*eight));
  // One when each call's session ends, at most one more from the script's own refresh. That one
  // can land in one run and not the other, so the four extra calls may add one more than theirs
  // (tennis: 6 for 4 calls, 15 for 8).
  CHECK(*four <= 4U * 2U + 1U);
  CHECK(*eight <= 8U * 2U + 1U);
  CHECK(*eight - *four <= 4U * 2U + 1U);
}

// Photoshop draws point text with its first baseline on a whole-pixel TySh anchor's y. The re-render used to match the top rows of ink instead, and a faint antialiased
// row above Patchy's glyphs counted as ink: 16 of the 25 words of the reporter's file came out a
// pixel low (GitHub issue 686). The re-render now puts its first baseline on the anchor when the
// two agree to within a pixel and a half, and keeps the ink pin when the anchor is further off
// (a transform that no longer describes the raster).
void ui_update_all_text_layers_puts_photoshop_baselines_on_the_anchor() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto installed = patchy::test::visual_test_font().family();
  constexpr int kInkTop = 40;
  const auto document_baseline_after_update = [&installed](double anchor_y) -> std::optional<double> {
    auto document = white_document();
    // Its raster stands in for Photoshop's: solid ink from row kInkTop down.
    auto layer = missing_font_text_layer(document, "HH", installed, kInkTop);
    layer.metadata()[patchy::kLayerMetadataPsdTextTransform] =
        patchy::serialize_layer_affine_transform(patchy::LayerAffineTransform{1.0, 0.0, 0.0, 1.0, 40.0, anchor_y});
    const auto id = document.add_layer(std::move(layer)).id();
    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Baseline"));
    QApplication::processEvents();
    trigger_type_action(window, "typeUpdateAllTextLayersAction");
    CHECK(layer_raster_status(window, id) == QStringLiteral("patchy_raster"));
    const auto* committed = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
    if (committed == nullptr) {
      return std::nullopt;
    }
    const auto transform = committed->metadata().find(patchy::kLayerMetadataTextTransform);
    const auto baseline = committed->metadata().find(patchy::kLayerMetadataTextFirstBaseline);
    if (transform == committed->metadata().end() || baseline == committed->metadata().end()) {
      return std::nullopt;
    }
    const auto parsed = patchy::parse_layer_affine_transform(transform->second);
    if (!parsed.has_value()) {
      return std::nullopt;
    }
    return (*parsed)[5] + std::stod(baseline->second);
  };
  // Far from the raster: the ink pin alone places the baseline.
  const auto pinned = document_baseline_after_update(kInkTop + 200.0);
  CHECK(pinned.has_value());
  if (!pinned.has_value()) {
    return;
  }
  const auto near = std::round(*pinned) + 1.0;
  const auto on_anchor = document_baseline_after_update(near);
  const auto too_far = document_baseline_after_update(std::round(*pinned) + 3.0);
  std::fprintf(stderr, "ink pin baseline %.3f; anchor %.1f -> %.3f; anchor %.1f -> %.3f\n", *pinned, near,
               on_anchor.value_or(-1.0), std::round(*pinned) + 3.0, too_far.value_or(-1.0));
  CHECK(on_anchor.has_value() && std::abs(*on_anchor - near) < 0.01);
  // A fractional anchor keeps the ink pin: Photoshop's own baseline for one is not a fixed
  // rounding of it (psd-tools clip-adjustment.psd).
  const auto fractional = document_baseline_after_update(near - 0.3);
  CHECK(fractional.has_value() && std::abs(*fractional - *pinned) < 0.01);
  CHECK(too_far.has_value() && std::abs(*too_far - *pinned) < 0.01);
}

// The same command on a PSD Photoshop wrote: every text layer is laid out and rendered by
// Patchy, and the save replaces Photoshop's TySh with Patchy's.
void ui_update_all_text_layers_rewrites_photoshop_text() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-auto-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  struct ImportedText {
    patchy::LayerId id;
    std::string name;
    std::vector<std::uint8_t> tysh;
  };
  std::vector<ImportedText> imported;
  for (const auto& layer : document.layers()) {
    if (!patchy::layer_is_text(layer)) {
      continue;
    }
    const auto problems = patchy::ui::text_font_problems_for_layer(layer);
    if (!problems.not_installed.isEmpty() || !problems.no_glyphs.isEmpty()) {
      patchy::test::skip("the fixture's font is not installed on this host");
    }
    const auto tysh = std::ranges::find_if(layer.unknown_psd_blocks(), [](const auto& block) { return block.key == "TySh"; });
    CHECK(tysh != layer.unknown_psd_blocks().end());
    imported.push_back(ImportedText{layer.id(), layer.name(),
                                    tysh != layer.unknown_psd_blocks().end() ? tysh->payload
                                                                             : std::vector<std::uint8_t>{}});
  }
  CHECK(!imported.empty());

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Photoshop Text"));
  QApplication::processEvents();
  trigger_type_action(window, "typeUpdateAllTextLayersAction");
  for (const auto& entry : imported) {
    CHECK(layer_raster_status(window, entry.id) == QStringLiteral("patchy_raster"));
  }
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  // Kept for the Photoshop open check (docs/photoshop-com.md).
  ensure_artifact_dir();
  if (QFile out(QStringLiteral("test-artifacts/issue686-update-all-photoshop.psd")); out.open(QIODevice::WriteOnly)) {
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  }
  const auto reopened = patchy::psd::DocumentIo::read(bytes);
  std::size_t rewritten = 0;
  for (const auto& layer : reopened.layers()) {
    const auto original =
        std::ranges::find_if(imported, [&layer](const ImportedText& entry) { return entry.name == layer.name(); });
    if (original == imported.end()) {
      continue;
    }
    const auto tysh = std::ranges::find_if(layer.unknown_psd_blocks(), [](const auto& block) { return block.key == "TySh"; });
    CHECK(tysh != layer.unknown_psd_blocks().end());
    if (tysh != layer.unknown_psd_blocks().end() && tysh->payload != original->tysh) {
      ++rewritten;
    }
  }
  CHECK(rewritten == imported.size());
}

// Column 11 of a layer's paragraph runs (the kept Photoshop settings), one entry per paragraph
// joined with "|"; a paragraph without the column gives "".
QString paragraph_settings_column(const patchy::Layer& layer) {
  const auto found = layer.metadata().find(patchy::kLayerMetadataTextParagraphRuns);
  if (found == layer.metadata().end()) {
    return QStringLiteral("(no paragraph runs)");
  }
  QStringList settings;
  for (const auto& line : QString::fromStdString(found->second).split(QLatin1Char('\n')).mid(1)) {
    settings << line.split(QLatin1Char('\t')).value(11);
  }
  return settings.join(QLatin1Char('|'));
}

// How many paragraph runs of a layer's saved TySh say /EveryLineComposer true (the normal
// paragraph sheets always say false).
int saved_every_line_paragraphs(const patchy::Layer& layer) {
  static constexpr std::string_view kKey = "/EveryLineComposer true";
  int count = 0;
  for (const auto& block : layer.unknown_psd_blocks()) {
    if (block.key != "TySh") {
      continue;
    }
    for (auto at = std::search(block.payload.begin(), block.payload.end(), kKey.begin(), kKey.end());
         at != block.payload.end();
         at = std::search(at + 1, block.payload.end(), kKey.begin(), kKey.end())) {
      ++count;
    }
  }
  return count;
}

// Type > Update All Text Layers and a save keep each paragraph's Photoshop line composer: an
// Adobe Every-line Composer paragraph stays Every-line, a Single-line one stays Single-line, and
// a layer with one of each keeps both. Patchy saved every paragraph it re-rendered as Single-line.
void ui_update_all_text_layers_keeps_the_line_composer() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto installed = patchy::test::visual_test_font().family();
  auto document = white_document();
  const auto two_paragraphs = [&](const std::string& name, int top, const char* first, const char* second) {
    auto layer = missing_font_text_layer(document, name, installed, top);
    layer.metadata()[patchy::kLayerMetadataText] = "First paragraph\nSecond paragraph";
    layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
        std::string("v6\n0\t16\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\t") + first +
        "\n16\t16\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\t" + second;
    return layer;
  };
  const auto every_id = document.add_layer(two_paragraphs("Every", 20, "everyline", "everyline")).id();
  const auto single_id = document.add_layer(missing_font_text_layer(document, "Single", installed, 100)).id();
  const auto mixed_id = document.add_layer(two_paragraphs("Mixed", 150, "everyline", "-")).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Line Composer"));
  QApplication::processEvents();
  trigger_type_action(window, "typeUpdateAllTextLayersAction");
  for (const auto id : {every_id, single_id, mixed_id}) {
    CHECK(layer_raster_status(window, id) == QStringLiteral("patchy_raster"));
  }
  const auto check = [&](const patchy::Document& checked, bool saved) {
    int found = 0;
    for (const auto& layer : checked.layers()) {
      if (layer.name() == "Every") {
        ++found;
        CHECK(paragraph_settings_column(layer) == QStringLiteral("everyline|everyline"));
        CHECK(!saved || saved_every_line_paragraphs(layer) == 2);
      } else if (layer.name() == "Single") {
        ++found;
        CHECK(!paragraph_settings_column(layer).contains(QStringLiteral("everyline")));
        CHECK(!saved || saved_every_line_paragraphs(layer) == 0);
      } else if (layer.name() == "Mixed") {
        ++found;
        CHECK(paragraph_settings_column(layer) == QStringLiteral("everyline|-"));
        CHECK(!saved || saved_every_line_paragraphs(layer) == 1);
      }
    }
    CHECK(found == 3);
  };
  check(std::as_const(MainWindowTestAccess::document(window)), false);
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  // Kept for the Photoshop open check (docs/photoshop-com.md).
  ensure_artifact_dir();
  if (QFile out(QStringLiteral("test-artifacts/line-composer-update-all.psd")); out.open(QIODevice::WriteOnly)) {
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  }
  check(patchy::psd::DocumentIo::read(bytes), true);
}

// The same on Photoshop 2026 files (local fixtures, README.txt beside them): the #672
// justify-modes file with Adobe Every-line Composer on its four layers, a layer whose first
// paragraph is Every-line and whose second is Single-line, and the #672 file itself, whose four
// paragraphs are Single-line and stay so.
void ui_update_all_text_layers_keeps_the_line_composer_if_available() {
  struct Fixture {
    const char* file;
    const char* artifact;
    int layers;
    const char* settings;
    int every_line_paragraphs;
  };
  const Fixture fixtures[] = {
      {"every-line-composer/justify-modes-every-line-photoshop.psd",
       "test-artifacts/line-composer-update-all-every-line.psd", 4, "everyline", 1},
      {"every-line-composer/two-paragraphs-every-then-single-photoshop.psd",
       "test-artifacts/line-composer-update-all-mixed.psd", 1, "everyline|-", 1},
      {"issue-672-justify-modes.psd", "test-artifacts/line-composer-update-all-single-line.psd", 4, "", 0},
  };
  for (const auto& fixture : fixtures) {
    patchy::test::skip_unless_exists(patchy::test::local_psd_fixture_path(fixture.file));
  }
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  for (const auto& fixture : fixtures) {
    auto document = patchy::psd::DocumentIo::read_file(patchy::test::local_psd_fixture_path(fixture.file));
    std::vector<patchy::LayerId> text_ids;
    for (const auto& layer : document.layers()) {
      if (!patchy::layer_is_text(layer)) {
        continue;
      }
      const auto problems = patchy::ui::text_font_problems_for_layer(layer);
      if (!problems.not_installed.isEmpty() || !problems.no_glyphs.isEmpty()) {
        patchy::test::skip("the fixtures' font (Arial) is not installed on this host");
      }
      text_ids.push_back(layer.id());
      CHECK(paragraph_settings_column(layer) == QLatin1String(fixture.settings));
    }
    CHECK(static_cast<int>(text_ids.size()) == fixture.layers);

    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Photoshop Line Composer"));
    QApplication::processEvents();
    trigger_type_action(window, "typeUpdateAllTextLayersAction");
    for (const auto id : text_ids) {
      CHECK(layer_raster_status(window, id) == QStringLiteral("patchy_raster"));
    }
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
    ensure_artifact_dir();
    if (QFile out(QString::fromLatin1(fixture.artifact)); out.open(QIODevice::WriteOnly)) {
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    }
    const auto reopened = patchy::psd::DocumentIo::read(bytes);
    int checked = 0;
    for (const auto& layer : reopened.layers()) {
      if (!patchy::layer_is_text(layer)) {
        continue;
      }
      ++checked;
      const auto settings = paragraph_settings_column(layer);
      if (settings != QLatin1String(fixture.settings)) {
        std::fprintf(stderr, "%s [%s]: saved \"%s\"\n", fixture.file, layer.name().c_str(),
                     settings.toUtf8().constData());
      }
      CHECK(settings == QLatin1String(fixture.settings));
      CHECK(saved_every_line_paragraphs(layer) == fixture.every_line_paragraphs);
    }
    CHECK(checked == fixture.layers);
  }
}

// What a type layer's file says Photoshop reads back: the anchor (the TySh translation, its click
// point), the anti-aliasing method and each run's kept character settings (runs column 16).
struct PhotoshopTextValues {
  double tx{0.0};
  double ty{0.0};
  QString anti_alias;
  QString run_settings;
};

std::optional<PhotoshopTextValues> photoshop_text_values(const patchy::Layer& layer) {
  const auto& metadata = layer.metadata();
  const auto transform = metadata.find(patchy::kLayerMetadataPsdTextTransform);
  if (transform == metadata.end()) {
    return std::nullopt;
  }
  const auto fields = QString::fromStdString(transform->second).split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if (fields.size() != 6) {
    return std::nullopt;
  }
  PhotoshopTextValues values;
  values.tx = fields[4].toDouble();
  values.ty = fields[5].toDouble();
  if (const auto found = metadata.find(patchy::kLayerMetadataTextAntiAlias); found != metadata.end()) {
    values.anti_alias = QString::fromStdString(found->second);
  }
  if (const auto found = metadata.find(patchy::kLayerMetadataTextRuns); found != metadata.end()) {
    // One entry per stretch of runs with the same settings: a re-render may split a run at a
    // paragraph break without changing what it says. "-" and a missing column both mean none.
    QStringList settings;
    for (const auto& line : QString::fromStdString(found->second).split(QLatin1Char('\n')).mid(1)) {
      auto value = line.split(QLatin1Char('\t')).value(16);
      if (value == QStringLiteral("-")) {
        value.clear();
      }
      if (settings.isEmpty() || settings.back() != value) {
        settings << value;
      }
    }
    values.run_settings = settings.join(QLatin1Char('|'));
  }
  return values;
}

// Type > Update All Text Layers and a save keep what Photoshop reads from each layer of a
// Photoshop file (the committed capture of scripts/dev/txt2/ps-capture-point-anchors.ps1): the
// anchor of right-aligned, centered two-paragraph, rotated and scaled point text and of a layer
// with a baseline shift, the kerning (manual 0, Optical, Metrics) and the anti-aliasing method.
// Patchy saved a centered or right-aligned layer's anchor at its left edge, every run as Metrics,
// and the method from the EngineData number (Testy's text-save leg, November 2026). A layer whose
// alignment the user then changes gets the anchor of the new alignment, where Patchy drew it.
void ui_update_all_text_layers_keeps_photoshop_anchor_kerning_and_anti_aliasing() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-anchors.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  struct Original {
    patchy::LayerId id;
    std::string name;
    PhotoshopTextValues values;
  };
  std::vector<Original> originals;
  for (const auto& layer : document.layers()) {
    if (!patchy::layer_is_text(layer)) {
      continue;
    }
    const auto problems = patchy::ui::text_font_problems_for_layer(layer);
    if (!problems.not_installed.isEmpty() || !problems.no_glyphs.isEmpty()) {
      patchy::test::skip("the fixture's font (Arial) is not installed on this host");
    }
    const auto values = photoshop_text_values(layer);
    CHECK(values.has_value());
    if (values.has_value()) {
      originals.push_back(Original{layer.id(), layer.name(), *values});
    }
  }
  CHECK(originals.size() == 8U);
  const auto original_named = [&originals](std::string_view name) -> const Original* {
    const auto found = std::ranges::find_if(originals, [name](const Original& entry) { return entry.name == name; });
    return found == originals.end() ? nullptr : &*found;
  };
  // The capture itself: what the test is about is in the file.
  for (const auto* name : {"right", "center-lines", "right-rotated", "center-scaled", "left-shift", "smooth"}) {
    CHECK(original_named(name) != nullptr);
  }
  if (const auto* manual = original_named("kern-manual"); manual != nullptr) {
    CHECK(manual->values.run_settings == QStringLiteral("kern:0"));
  }
  if (const auto* optical = original_named("kern-optical"); optical != nullptr) {
    CHECK(optical->values.run_settings == QStringLiteral("kern:optical"));
  }
  if (const auto* smooth = original_named("smooth"); smooth != nullptr) {
    CHECK(smooth->values.anti_alias == QString::number(patchy::kTextAntiAliasSmooth));
  }

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Photoshop Anchors"));
  QApplication::processEvents();
  trigger_type_action(window, "typeUpdateAllTextLayersAction");
  for (const auto& entry : originals) {
    CHECK(layer_raster_status(window, entry.id) == QStringLiteral("patchy_raster"));
  }
  const auto save_and_reopen = [&window](const char* artifact) {
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
    // Kept for the Photoshop readback (docs/photoshop-com.md).
    ensure_artifact_dir();
    if (QFile out(QString::fromLatin1(artifact)); out.open(QIODevice::WriteOnly)) {
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    }
    return patchy::psd::DocumentIo::read(bytes);
  };
  const auto reopened = save_and_reopen("test-artifacts/point-anchors-update-all.psd");
  int checked = 0;
  for (const auto& layer : reopened.layers()) {
    const auto* original = original_named(layer.name());
    if (original == nullptr) {
      continue;
    }
    ++checked;
    const auto saved = photoshop_text_values(layer);
    CHECK(saved.has_value());
    if (!saved.has_value()) {
      continue;
    }
    if (std::abs(saved->tx - original->values.tx) > 0.001 || std::abs(saved->ty - original->values.ty) > 0.001 ||
        saved->anti_alias != original->values.anti_alias || saved->run_settings != original->values.run_settings) {
      std::fprintf(stderr, "%s: anchor %.4f, %.4f saved as %.4f, %.4f; anti-alias %s as %s; runs \"%s\" as \"%s\"\n",
                   layer.name().c_str(), original->values.tx, original->values.ty, saved->tx, saved->ty,
                   original->values.anti_alias.toUtf8().constData(), saved->anti_alias.toUtf8().constData(),
                   original->values.run_settings.toUtf8().constData(), saved->run_settings.toUtf8().constData());
    }
    CHECK(std::abs(saved->tx - original->values.tx) < 0.001);
    CHECK(std::abs(saved->ty - original->values.ty) < 0.001);
    CHECK(saved->anti_alias == original->values.anti_alias);
    CHECK(saved->run_settings == original->values.run_settings);
  }
  CHECK(checked == static_cast<int>(originals.size()));

  // A second update of the same session changes nothing more (the anchor rides along).
  trigger_type_action(window, "typeUpdateAllTextLayersAction");
  const auto again = save_and_reopen("test-artifacts/point-anchors-update-all-twice.psd");
  for (const auto& layer : again.layers()) {
    const auto* original = original_named(layer.name());
    const auto saved = photoshop_text_values(layer);
    if (original == nullptr || !saved.has_value()) {
      continue;
    }
    CHECK(std::abs(saved->tx - original->values.tx) < 0.001);
    CHECK(std::abs(saved->ty - original->values.ty) < 0.001);
  }

  // The right-aligned layer becomes centered: its anchor is now the middle of the line Patchy
  // drew, no longer the file's right end.
  const auto* right = original_named("right");
  CHECK(right != nullptr);
  if (right == nullptr) {
    return;
  }
  MainWindowTestAccess::select_layers(window, {right->id}, right->id);
  QApplication::processEvents();
  trigger_type_action(window, "typeAlignCenterAction");
  const auto* centered = std::as_const(MainWindowTestAccess::document(window)).find_layer(right->id);
  CHECK(centered != nullptr);
  if (centered == nullptr) {
    return;
  }
  CHECK(!centered->metadata().contains(patchy::kLayerMetadataTextFileAnchor));
  CHECK(centered->metadata().contains(patchy::kLayerMetadataTextAnchorX));
  const auto ink_left = static_cast<double>(centered->bounds().x);
  const auto ink_right = static_cast<double>(centered->bounds().x + centered->bounds().width);
  const auto recentered = save_and_reopen("test-artifacts/point-anchors-recentered.psd");
  for (const auto& layer : recentered.layers()) {
    if (layer.name() != "right") {
      continue;
    }
    const auto saved = photoshop_text_values(layer);
    CHECK(saved.has_value());
    if (!saved.has_value()) {
      continue;
    }
    std::fprintf(stderr, "right, centered: anchor %.4f (raster %.0f to %.0f), was %.4f\n", saved->tx, ink_left,
                 ink_right, right->values.tx);
    // Within a few pixels of the middle of the layer's raster (the buffer has a little bleed),
    // and well away from both of its ends.
    CHECK(std::abs(saved->tx - (ink_left + ink_right) / 2.0) < 4.0);
    CHECK(saved->tx - ink_left > 20.0 && ink_right - saved->tx > 20.0);
  }
}

// Type > Replace All Missing Fonts: no dialog; each missing family takes the dialog's
// recommendation (the substitute table's pick for Helvetica), a family with none takes the
// default text family, locked layers keep theirs, and the whole pass is one undo step.
void ui_replace_all_missing_fonts_uses_recommendations_then_the_default() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto helvetica = QStringLiteral("Helvetica");
  const bool helvetica_missing = !patchy::ui::available_text_family_match(helvetica).has_value();
  auto document = white_document();
  const auto missing_id = document.add_layer(missing_font_text_layer(document, "Unlisted", kMissing, 20)).id();
  std::optional<patchy::LayerId> helvetica_id;
  if (helvetica_missing) {
    helvetica_id = document.add_layer(missing_font_text_layer(document, "Headline", helvetica, 60)).id();
  }
  auto locked = missing_font_text_layer(document, "Locked", kOtherMissing, 100);
  locked.set_lock_flags(patchy::kLayerLockAll);
  const auto locked_id = document.add_layer(std::move(locked)).id();
  patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
  auto child = missing_font_text_layer(document, "Grouped", kMissing, 140);
  const auto grouped_id = child.id();
  group.add_child(std::move(child));
  document.add_layer(std::move(group));

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Replace All"));
  QApplication::processEvents();
  // The command never asks: a dialog here would block the trigger.
  const auto depth_before = MainWindowTestAccess::active_session_undo_depth(window);
  trigger_type_action(window, "typeReplaceAllMissingFontsAction");
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before + 1);
  const auto fallback = patchy::ui::default_text_family();
  CHECK(layer_font(window, missing_id) == fallback);
  CHECK(layer_font(window, grouped_id) == fallback);
  CHECK(!layer_has_font_problems(window, missing_id) && !layer_has_font_problems(window, grouped_id));
  if (helvetica_id.has_value()) {
    const auto substitutes = patchy::ui::installed_text_font_substitutes(helvetica, QStringLiteral("Headline"));
    const auto expected = substitutes.empty() ? fallback : substitutes.front().family;
    std::fprintf(stderr, "Helvetica became %s (expected %s)\n", layer_font(window, *helvetica_id).toUtf8().constData(),
                 expected.toUtf8().constData());
    CHECK(layer_font(window, *helvetica_id) == expected);
    CHECK(!layer_has_font_problems(window, *helvetica_id));
  }
  CHECK(layer_font(window, locked_id) == kOtherMissing);
  CHECK(status_message(window).contains(QStringLiteral("locked")));

  MainWindowTestAccess::undo(window);
  process_events_for(100);
  CHECK(layer_font(window, missing_id) == kMissing);
  CHECK(layer_font(window, grouped_id) == kMissing);

  // Nothing missing: no change, and the status bar says so.
  MainWindow clean;
  show_window(clean);
  clean.add_document_session(white_document(), QStringLiteral("No Missing"));
  QApplication::processEvents();
  const auto clean_depth = MainWindowTestAccess::active_session_undo_depth(clean);
  trigger_type_action(clean, "typeReplaceAllMissingFontsAction");
  CHECK(MainWindowTestAccess::active_session_undo_depth(clean) == clean_depth);
  CHECK(status_message(clean) == QStringLiteral("This document has no missing fonts"));
}

// GitHub issue 669 follow-ups: a row shows its name in bold with the style in brackets after the
// family, split as the options bar splits a missing font ("Museo Sans Rounded (500)"), while
// Resolve still replaces the whole name. A name with no style shows whole, with no brackets.
void ui_missing_fonts_dialog_shows_family_and_style_apart() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const ReplacementMemoryReset memory;  // the pick below is remembered (issue 692)
  const auto styled = QStringLiteral("Museo Sans Rounded 500");
  const auto plain = QStringLiteral("Anydore");
  for (const auto& family : {styled, plain}) {
    if (patchy::ui::available_text_family_match(family).has_value() ||
        patchy::ui::available_text_family_style_match(family).has_value()) {
      patchy::test::skip("the test font is installed on this host");
    }
  }
  const auto replacement = patchy::test::visual_test_font().family();
  CHECK(QFontDatabase::families().contains(replacement));
  auto document = white_document();
  const auto plain_id = document.add_layer(missing_font_text_layer(document, "Plain", plain, 20)).id();
  const auto styled_id = document.add_layer(missing_font_text_layer(document, "Styled", styled, 70)).id();
  const auto second_id = document.add_layer(missing_font_text_layer(document, "Second", styled, 120)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Split Names"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto styled_row = missing_font_row(dialog, styled);
        const auto plain_row = missing_font_row(dialog, plain);
        CHECK(styled_row >= 0 && plain_row >= 0);
        // One bold label holds the family and the bracketed style; the property keeps the whole name.
        auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingFontName%1").arg(styled_row));
        CHECK(name != nullptr && name->text() == QStringLiteral("Museo Sans Rounded (500)") && name->font().bold());
        CHECK(name != nullptr && name->property(patchy::ui::kMissingFontFullNameProperty).toString() == styled);
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingFontStyle%1").arg(styled_row)) == nullptr);
        auto* plain_name = dialog.findChild<QLabel*>(QStringLiteral("missingFontName%1").arg(plain_row));
        CHECK(plain_name != nullptr && plain_name->text() == plain && plain_name->font().bold());
        save_widget_artifact("ui_missing_fonts_dialog_family_and_style", dialog);
        auto* plain_check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(plain_row));
        auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(
            QStringLiteral("missingFontReplacementCombo%1").arg(styled_row));
        auto* resolve = dialog.findChild<QPushButton*>(QStringLiteral("missingFontsResolveButton"));
        CHECK(plain_check != nullptr && picker != nullptr && resolve != nullptr);
        if (plain_check == nullptr || picker == nullptr || resolve == nullptr) {
          dialog.reject();
          return;
        }
        // The row list is as wide as its widest row: a long "Suggested:" line used to push the
        // pickers past its right edge, where they were cut off.
        auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("missingFontsScroll"));
        CHECK(scroll != nullptr);
        if (scroll != nullptr) {
          CHECK(picker->mapTo(scroll->viewport(), QPoint(picker->width(), 0)).x() <= scroll->viewport()->width());
        }
        plain_check->setChecked(false);
        picker->setCurrentFont(QFont(replacement));
        resolve->click();
      },
      seen);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(layer_font(window, styled_id) == replacement);
  CHECK(layer_font(window, second_id) == replacement);
  CHECK(layer_font(window, plain_id) == plain);
}

// GitHub issue 833: the dialog lists the missing fonts by name, not in layer-stack order. The
// family part sorts first and the style after it, as each row shows them, so the faces of one
// family sit together ("Core Mellow (Regular)" before "Core Mellow Cn", which a sort of the whole
// names would put the other way round); case is ignored and digits compare as numbers. A row still
// answers for its own font: Resolve with only the last row ticked changes that font's layer alone.
void ui_missing_fonts_dialog_lists_fonts_by_name() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;  // the pick below is remembered (issue 692)
  // Top of the layer stack first: the order the rows had before.
  const QStringList stack_order{QStringLiteral("Zeta"),           QStringLiteral("Core Mellow Cn Bold"),
                                QStringLiteral("alpha"),          QStringLiteral("Font 10"),
                                QStringLiteral("Core Mellow Regular"), QStringLiteral("Font 2"),
                                QStringLiteral("Core Mellow Cn")};
  const QStringList by_name{QStringLiteral("alpha"),          QStringLiteral("Core Mellow Regular"),
                            QStringLiteral("Core Mellow Cn"), QStringLiteral("Core Mellow Cn Bold"),
                            QStringLiteral("Font 2"),         QStringLiteral("Font 10"),
                            QStringLiteral("Zeta")};
  for (const auto& family : stack_order) {
    if (patchy::ui::available_text_family_match(family).has_value() ||
        patchy::ui::available_text_family_style_match(family).has_value()) {
      patchy::test::skip("a test font is installed on this host");
    }
  }
  const auto replacement = patchy::test::visual_test_font().family();
  CHECK(QFontDatabase::families().contains(replacement));
  auto document = white_document();
  // add_layer puts each layer on top, so the bottom of the stack goes in first. It is a second
  // layer in the top layer's font: it joins that font's row.
  const auto second_zeta_id =
      document.add_layer(missing_font_text_layer(document, "Zeta again", stack_order.at(0), 200)).id();
  std::vector<patchy::LayerId> ids(static_cast<std::size_t>(stack_order.size()));
  for (auto index = stack_order.size() - 1; index >= 0; --index) {
    const auto& family = stack_order.at(index);
    ids[static_cast<std::size_t>(index)] =
        document
            .add_layer(missing_font_text_layer(document, family.toStdString(), family,
                                               4 + 28 * static_cast<int>(index)))
            .id();
  }

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Sorted Rows"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        // More than five rows scroll inside the dialog; make it tall enough that the saved image
        // shows them all.
        if (auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("missingFontsScroll"));
            scroll != nullptr && scroll->widget() != nullptr) {
          const auto hidden = scroll->widget()->height() - scroll->viewport()->height();
          if (hidden > 0) {
            dialog.resize(dialog.width(), dialog.height() + hidden);
            process_events_for(50);
          }
        }
        save_widget_artifact("ui_missing_fonts_dialog_rows_by_name", dialog);
        QStringList rows;
        for (int index = 0; index < 32; ++index) {
          auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingFontName%1").arg(index));
          if (name == nullptr) {
            break;
          }
          rows.push_back(name->property(patchy::ui::kMissingFontFullNameProperty).toString());
        }
        if (rows != by_name) {
          std::fprintf(stderr, "  rows: %s\n", rows.join(QStringLiteral(", ")).toUtf8().constData());
        }
        CHECK(rows == by_name);
        auto* second_row = dialog.findChild<QLabel*>(QStringLiteral("missingFontName1"));
        CHECK(second_row != nullptr && second_row->text() == QStringLiteral("Core Mellow (Regular)"));
        // Only the last row stays ticked; its picker's font goes to its own font's layers.
        const auto last = missing_font_row_widgets(dialog, stack_order.at(0));
        if (last.check == nullptr || last.picker == nullptr || last.resolve == nullptr) {
          dialog.reject();
          return;
        }
        for (const auto& family : by_name) {
          if (const auto row = missing_font_row_widgets(dialog, family); row.check != nullptr) {
            row.check->setChecked(family == stack_order.at(0));
          }
        }
        last.picker->setCurrentFont(QFont(replacement));
        last.resolve->click();
      },
      seen);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(layer_font(window, ids[0]) == replacement);
  CHECK(layer_font(window, second_zeta_id) == replacement);
  for (qsizetype index = 1; index < stack_order.size(); ++index) {
    CHECK(layer_font(window, ids[static_cast<std::size_t>(index)]) == stack_order.at(index));
  }
}

// Opening a document with missing fonts shows the dialog (Photoshop does); "Don't show when
// opening documents" turns that off, and Type > Resolve Missing Fonts still opens it.
void ui_missing_fonts_dialog_shows_on_open_until_turned_off() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  ensure_artifact_dir();
  const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/missing_fonts_on_open.psd"));

  MainWindow window;
  show_window(window);
  {
    const auto bytes = psd_with_missing_font(window, QStringLiteral("Missing"));
    CHECK(!bytes.empty());
    if (bytes.empty()) {
      return;
    }
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    file.close();
  }

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [](QDialog& dialog) {
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingFontName0")) != nullptr);
        auto* row = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck0"));
        CHECK(row != nullptr && row->isChecked());
        auto* dont_show = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontsDontShowCheck"));
        CHECK(dont_show != nullptr && !dont_show->isChecked());
        if (dont_show != nullptr) {
          dont_show->setChecked(true);
        }
        dialog.reject();
      },
      seen);
  const auto tabs_before = MainWindowTestAccess::document_tab_count(window);
  MainWindowTestAccess::open_document_path(window, path);
  process_events_for(100);
  CHECK(*seen == 1);
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("imports/showMissingFontsDialog"), true).toBool());
  // Cancel keeps the document open with its fonts as they were (issue 463 follow-up).
  CHECK(MainWindowTestAccess::document_tab_count(window) == tabs_before + 1);
  const auto opened = first_text_layer_id(std::as_const(MainWindowTestAccess::document(window)).layers());
  CHECK(opened.has_value() && patchy::ui::text_font_replacement_key(layer_font(window, *opened))
                                  .startsWith(QStringLiteral("qzxqz")));

  // Off: a second open stays quiet (the poller would count a dialog and close it).
  handle_missing_fonts_dialog([](QDialog& dialog) { dialog.reject(); }, seen, 10);
  MainWindowTestAccess::open_document_path(window, path);
  process_events_for(400);
  CHECK(*seen == 1);

  // The menu entry still offers it.
  handle_missing_fonts_dialog([](QDialog& dialog) { dialog.reject(); }, seen);
  window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"))->trigger();
  process_events_for(100);
  CHECK(*seen == 2);
}

// Cancel is the way to keep every font (issue 463 follow-up; the "Don't Resolve" button is gone):
// with every row ticked by default, Cancel (and Escape) closes the dialog, changes no layer, adds no
// undo step, and still saves the "Don't show" box (issue 169 follow-up).
void ui_missing_fonts_cancel_keeps_fonts_and_saves_dont_show() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  auto document = white_document();
  const auto layer_id = document.add_layer(missing_font_text_layer(document, "Only", kMissing, 20)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Dont Resolve"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [](QDialog& dialog) {
        auto* resolve = dialog.findChild<QPushButton*>(QStringLiteral("missingFontsResolveButton"));
        auto* dont_show = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontsDontShowCheck"));
        CHECK(resolve != nullptr && dont_show != nullptr);
        if (resolve == nullptr || dont_show == nullptr) {
          dialog.reject();
          return;
        }
        // A single row: no divider. It starts ticked, so Resolve Fonts is enabled.
        CHECK(dialog.findChildren<QFrame*>(QStringLiteral("missingFontsRowDivider")).isEmpty());
        auto* row = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck0"));
        CHECK(row != nullptr && row->isChecked());
        CHECK(resolve->isEnabled() && resolve->text() == QStringLiteral("Resolve Fonts"));
        auto* cancel = dialog.findChild<QPushButton*>(QStringLiteral("missingFontsCancelButton"));
        CHECK(cancel != nullptr);
        dont_show->setChecked(true);
        if (cancel == nullptr) {
          dialog.reject();
          return;
        }
        cancel->click();
      },
      seen);
  const auto depth_before = MainWindowTestAccess::active_session_undo_depth(window);
  window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"))->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(find_top_level_dialog(QStringLiteral("missingFontsDialog")) == nullptr ||
        !find_top_level_dialog(QStringLiteral("missingFontsDialog"))->isVisible());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before);
  CHECK(layer_font(window, layer_id) == kMissing);
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("imports/showMissingFontsDialog"), true).toBool());

  // Escape is Cancel too, and the box saves the other way as well.
  handle_missing_fonts_dialog(
      [](QDialog& dialog) {
        auto* dont_show = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontsDontShowCheck"));
        CHECK(dont_show != nullptr && dont_show->isChecked());
        if (dont_show != nullptr) {
          dont_show->setChecked(false);
        }
        send_key(dialog, Qt::Key_Escape);
      },
      seen);
  window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"))->trigger();
  process_events_for(200);
  CHECK(*seen == 2);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before);
  CHECK(layer_font(window, layer_id) == kMissing);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/showMissingFontsDialog"), false).toBool());
}

// GitHub issue 185: Free Transform on imported type whose font is missing gave no warning.
// Photoshop asks and then transforms the saved pixels; so does Patchy now. Cancel leaves the layer
// as it was; Continue scales its pixels and keeps the font. Patchy-made type whose font is
// substituted is untouched by this: it re-renders in the substitute without a question, by design
// (on Linux every Arial layer is one of those).
void ui_transforming_missing_font_text_warns_and_keeps_its_pixels() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SettingsValueRestorer restorer(QStringLiteral("text/warnMissingFontsOnTransform"));
  patchy::ui::app_settings().setValue(QStringLiteral("text/warnMissingFontsOnTransform"), true);
  MainWindow window;
  show_window(window);
  const auto bytes = psd_with_missing_font(window, QStringLiteral("Scale me"));
  CHECK(!bytes.empty());
  if (bytes.empty()) {
    return;
  }
  auto imported = patchy::psd::DocumentIo::read(bytes);
  const auto id = first_text_layer_id(std::as_const(imported).layers());
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  imported.set_active_layer(*id);
  window.add_document_session(std::move(imported), QStringLiteral("Imported"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(*id);
  CHECK(layer != nullptr && !patchy::ui::missing_text_families_for_layer(*layer).isEmpty());
  CHECK(layer != nullptr && layer->metadata().contains(patchy::kLayerMetadataPsdTextTransform));
  if (layer == nullptr) {
    return;
  }
  const auto font_before = layer_font(window, *id);
  const auto size_before = layer->metadata().at(patchy::kLayerMetadataTextSize);
  const auto scale_and_commit = [&](int grow) {
    const auto rect = canvas->active_layer_document_rect();
    CHECK(rect.has_value());
    require_action(window, "editFreeTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->free_transform_active());
    if (rect.has_value()) {
      const auto corner = canvas->widget_position_for_document_point(rect->bottomRight() + QPoint(1, 1));
      drag(*canvas, corner, corner + QPoint(grow, grow / 3));
    }
    QApplication::processEvents();
    send_key(*canvas, Qt::Key_Return);
    process_events_for(150);
  };
  const auto before = canvas->active_layer_document_rect();
  CHECK(before.has_value());

  auto answered = std::make_shared<int>(0);
  answer_message_box(QStringLiteral("missingFontTransformMessageBox"), false, answered);
  scale_and_commit(120);
  CHECK(*answered == 1);
  CHECK(!canvas->free_transform_active());
  CHECK(canvas->active_layer_document_rect() == before);
  CHECK(layer_font(window, *id) == font_before);

  answer_message_box(QStringLiteral("missingFontTransformMessageBox"), true, answered);
  scale_and_commit(120);
  CHECK(*answered == 2);
  const auto after = canvas->active_layer_document_rect();
  CHECK(before.has_value() && after.has_value() && after->width() > before->width() + 40);
  // Not re-rendered in a substitute: the font is still the one the file names, and the size was
  // not folded into a new point size (the scale rides the transform).
  CHECK(layer_font(window, *id) == font_before);
  layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(*id);
  CHECK(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataTextSize) == size_before);
  save_widget_artifact("ui_transforming_missing_font_text_after", window);

  // Automation never sees the question (a script or connector run would hang on it): the
  // transform goes ahead as if Continue were pressed. The poller only closes a stray prompt.
  window.set_cli_automation_mode(true);
  const auto automated_before = canvas->active_layer_document_rect();
  answer_message_box(QStringLiteral("missingFontTransformMessageBox"), true, answered, 20);
  scale_and_commit(60);
  process_events_for(450);
  CHECK(*answered == 2);
  CHECK(!canvas->free_transform_active());
  const auto automated_after = canvas->active_layer_document_rect();
  CHECK(automated_before.has_value() && automated_after.has_value() &&
        automated_after->width() > automated_before->width());
  CHECK(layer_font(window, *id) == font_before);
  window.set_cli_automation_mode(false);

  // Patchy-made type whose font is substituted (here: renamed in place) keeps re-rendering through
  // the transform as before: no question, and the scale folds into the point size.
  window.add_document_session(white_document(), QStringLiteral("Patchy type"));
  const auto family = patchy::test::visual_test_font().family();
  if (auto* combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo")); combo != nullptr) {
    combo->setCurrentFont(QFont(family));
  }
  MainWindowTestAccess::add_text_at(window, QPoint(40, 60));
  QApplication::processEvents();
  auto* patchy_canvas = require_canvas(window);
  auto* editor = patchy_canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  QTest::keyClicks(editor, QStringLiteral("Scale me"));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  process_events_for(150);
  const auto patchy_id = MainWindowTestAccess::document(window).active_layer_id();
  CHECK(patchy_id.has_value());
  if (!patchy_id.has_value()) {
    return;
  }
  {
    auto* patchy_layer = MainWindowTestAccess::document(window).find_layer(*patchy_id);
    CHECK(patchy_layer != nullptr);
    if (patchy_layer == nullptr) {
      return;
    }
    auto& metadata = patchy_layer->metadata();
    metadata[patchy::kLayerMetadataTextFont] = kMissing.toStdString();
    if (const auto runs = metadata.find(patchy::kLayerMetadataTextRuns); runs != metadata.end()) {
      runs->second = QString::fromStdString(runs->second)
                         .replace(QString::fromUtf8(QUrl::toPercentEncoding(family)), kMissing)
                         .replace(family, kMissing)
                         .toStdString();
    }
  }
  MainWindowTestAccess::refresh_layer_ui(window);
  const auto* patchy_layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(*patchy_id);
  CHECK(patchy_layer != nullptr && !patchy::ui::missing_text_families_for_layer(*patchy_layer).isEmpty());
  CHECK(patchy_layer != nullptr && !patchy_layer->metadata().contains(patchy::kLayerMetadataPsdTextTransform));
  if (patchy_layer == nullptr) {
    return;
  }
  const auto patchy_size_before = patchy_layer->metadata().at(patchy::kLayerMetadataTextSize);
  canvas = patchy_canvas;
  answer_message_box(QStringLiteral("missingFontTransformMessageBox"), false, answered, 20);
  scale_and_commit(120);
  process_events_for(450);
  CHECK(*answered == 2);
  CHECK(!patchy_canvas->free_transform_active());
  patchy_layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(*patchy_id);
  CHECK(patchy_layer != nullptr && patchy_layer->metadata().at(patchy::kLayerMetadataTextSize) != patchy_size_before);
}

}  // namespace

// Scripts, the connector and --headless runs never see the Missing Fonts dialog on open,
// whatever the preference says: both automation forms (app-wide CLI/connector mode and an
// unattended script run) open the document and leave no modal behind. The perf harness,
// which drives MainWindow without a script, sat in this dialog for hours on October 25,
// 2026; this pins the paths real automation takes.
void ui_unattended_open_skips_the_missing_fonts_dialog() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  ensure_artifact_dir();
  const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/missing_fonts_unattended.psd"));

  MainWindow window;
  show_window(window);
  {
    const auto bytes = psd_with_missing_font(window, QStringLiteral("Missing"));
    CHECK(!bytes.empty());
    if (bytes.empty()) {
      return;
    }
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    file.close();
  }

  // The poller only closes a stray dialog so a regression fails instead of hanging.
  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog([](QDialog& dialog) { dialog.reject(); }, seen, 40);

  // CLI automation mode (--headless, --run-script, the invisible connector).
  window.set_cli_automation_mode(true);
  const auto tabs_before = MainWindowTestAccess::document_tab_count(window);
  MainWindowTestAccess::open_document_path(window, path);
  process_events_for(300);
  CHECK(*seen == 0);
  CHECK(MainWindowTestAccess::document_tab_count(window) == tabs_before + 1);
  window.set_cli_automation_mode(false);

  // An unattended script run (every connector request and --run-script execution) in an
  // otherwise attended window: app.open goes through the same gate.
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("unattended-open");
  options.unattended = true;
  const auto tabs_before_script = MainWindowTestAccess::document_tab_count(window);
  CHECK(host.run_source(QStringLiteral("app.open('%1');").arg(path), std::move(options)));
  for (int waited = 0; host.run_active() && waited < 10000; waited += 20) {
    process_events_for(20);
  }
  process_events_for(300);
  CHECK(!host.run_active());
  CHECK(*seen == 0);
  retire_missing_fonts_dialog_pollers();
  CHECK(MainWindowTestAccess::document_tab_count(window) == tabs_before_script + 1);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/showMissingFontsDialog"), true).toBool());
}

// The suite's Latin font as the substitute table's stand-in for Helvetica (Arial on Windows and
// macOS, Liberation Sans on Linux; GitHub issue 463). Skips on a host that has Helvetica itself or
// registered none of its substitutes.
patchy::ui::TextFontSubstitute helvetica_substitute_or_skip() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  if (patchy::ui::available_text_family_match(QStringLiteral("Helvetica")).has_value()) {
    patchy::test::skip("Helvetica is installed on this host");
  }
  const auto substitutes = patchy::ui::installed_text_font_substitutes(QStringLiteral("Helvetica"),
                                                                       QStringLiteral("Headline"));
  if (substitutes.empty()) {
    patchy::test::skip("no Helvetica substitute is registered on this host");
  }
  return substitutes.front();
}

// GitHub issue 463: Resolve Missing Fonts starts a listed font's picker on the installed
// substitute and says how close it is; the row starts ticked, and a font the table does not list
// keeps today's fallback with no suggestion line.
void ui_missing_fonts_dialog_offers_the_installed_substitute_first() {
  const auto substitute = helvetica_substitute_or_skip();
  // The shipped default, so the saved dialog image shows what a user sees.
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  CHECK(substitute.match == patchy::FontSubstituteMatch::metric);
  const auto helvetica = QStringLiteral("Helvetica");
  auto document = white_document();
  const auto id = document.add_layer(missing_font_text_layer(document, "Headline", helvetica, 20)).id();
  document.add_layer(missing_font_text_layer(document, "Other", kMissing, 80));

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Substitutes"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto row = missing_font_row(dialog, helvetica);
        const auto other_row = missing_font_row(dialog, kMissing);
        CHECK(row >= 0 && other_row >= 0);
        auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(row));
        auto* picker =
            dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo%1").arg(row));
        auto* suggestion = dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion%1").arg(row));
        CHECK(check != nullptr && check->isChecked());
        CHECK(picker != nullptr && picker->currentFont().family() == substitute.family);
        CHECK(suggestion != nullptr &&
              suggestion->text() == QStringLiteral("%1 (same character widths)").arg(substitute.family));
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion%1").arg(other_row)) == nullptr);
        save_widget_artifact("ui_missing_fonts_dialog_suggests_substitute", dialog);
        dialog.reject();
      },
      seen);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(layer_font(window, id) == helvetica);
}

// The font the question before an edit starts on.
QString prompt_font(const QDialog& box) {
  const auto* picker = box.findChild<QFontComboBox*>(QStringLiteral("missingTextFontPicker0"));
  return picker == nullptr ? QString() : picker->currentFont().family();
}

// The question before such an edit has a font list (GitHub issue 844): the edit opens in the font
// picked there, the layer keeps its own until the edit is applied, and the next edit starts on it.
void ui_missing_font_edit_prompt_picks_the_font() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const SettingsValueRestorer remembered(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey));
  const SettingsValueRestorer recent(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
  const auto missing = QStringLiteral("PatchyDefinitelyMissingFont844");
  auto document = white_document();
  const auto id = document.add_layer(missing_font_text_layer(document, "Headline", missing, 40)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Pick Font"));
  QApplication::processEvents();
  QString start;
  QString chosen;
  int asked = 0;
  const auto editor = [&window] {
    return require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  };
  // Cancel: no edit.
  when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&](QDialog& prompt) {
    ++asked;
    answer_missing_font_question(prompt, false);
  });
  MainWindowTestAccess::edit_text_layer(window, id);
  process_events_for(100);
  CHECK(asked == 1 && editor() == nullptr);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Canceled text edit"));
  // Another font than the one suggested.
  when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&](QDialog& prompt) {
    ++asked;
    auto* picker = prompt.findChild<QFontComboBox*>(QStringLiteral("missingTextFontPicker0"));
    CHECK(picker != nullptr && picker->isVisible());
    start = picker->currentFont().family();
    for (const auto& family : {QStringLiteral("Arial"), QStringLiteral("Liberation Sans"), QStringLiteral("DejaVu Sans"),
                               QStringLiteral("Segoe UI"), QStringLiteral("Helvetica")}) {
      if (const int row = picker->findText(family, Qt::MatchExactly); row >= 0 && family != start) {
        picker->setCurrentIndex(row);
        Q_EMIT picker->activated(row);
        break;
      }
    }
    chosen = picker->currentFont().family();
    save_widget_artifact("ui_missing_font_edit_prompt", prompt);
    answer_missing_font_question(prompt, true);
  });
  MainWindowTestAccess::edit_text_layer(window, id);
  process_events_for(200);
  CHECK(asked == 2 && editor() != nullptr && !chosen.isEmpty() && chosen != start);
  CHECK(layer_font(window, id) == missing);
  editor()->insertPlainText(QStringLiteral("x"));
  auto* apply = window.findChild<QAbstractButton*>(QStringLiteral("textApplyButton"));
  CHECK(apply != nullptr);
  apply->click();
  process_events_for(100);
  CHECK(layer_font(window, id) == chosen);
  // The same missing font in another layer starts on that choice.
  const auto other = MainWindowTestAccess::document(window)
                         .add_layer(missing_font_text_layer(MainWindowTestAccess::document(window), "Second", missing, 90))
                         .id();
  MainWindowTestAccess::document(window).set_active_layer(other);
  when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&](QDialog& prompt) {
    ++asked;
    auto* picker = prompt.findChild<QFontComboBox*>(QStringLiteral("missingTextFontPicker0"));
    CHECK(picker != nullptr && picker->currentFont().family() == chosen);
    answer_missing_font_question(prompt, false);
  });
  MainWindowTestAccess::edit_text_layer(window, other);
  process_events_for(100);
  CHECK(asked == 3);
}

// An edit of several layers asks once for all of them, a Cancel ends it with nothing changed, and
// a family chosen in the options bar is the answer itself (GitHub issue 844).
void ui_missing_font_edits_of_several_layers_ask_once() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const SettingsValueRestorer remembered(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey));
  const SettingsValueRestorer recent(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
  const auto missing = QStringLiteral("PatchyDefinitelyMissingFont844c");
  auto document = white_document();
  std::vector<patchy::LayerId> ids;
  for (int i = 0; i < 3; ++i) {
    ids.push_back(document.add_layer(missing_font_text_layer(document, "Headline", missing, 20 + i * 40)).id());
  }
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Several"));
  QApplication::processEvents();
  int asked = 0;
  const auto answer = [&asked](bool accept) {
    when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&asked, accept](QDialog& question) {
      ++asked;
      answer_missing_font_question(question, accept);
      // Another one would stay open: count and close it.
      QTimer::singleShot(150, qApp, [&asked] {
        if (auto* again = find_top_level_dialog(QStringLiteral("missingTextFontDialog")); again != nullptr) {
          ++asked;
          again->reject();
        }
      });
    });
  };
  const auto steps = [&window] { return MainWindowTestAccess::active_session_undo_depth(window); };
  const auto before = steps();
  answer(false);
  const auto none = MainWindowTestAccess::replace_text(window, QStringLiteral("Head"), QStringLiteral("Foot"), ids);
  process_events_for(200);
  CHECK(asked == 1 && none.cancelled && none.replaced == 0 && none.layers == 0 && steps() == before);
  answer(true);
  const auto all = MainWindowTestAccess::replace_text(window, QStringLiteral("Head"), QStringLiteral("Foot"), ids);
  process_events_for(200);
  CHECK(asked == 2 && !all.cancelled && all.replaced == 3 && all.layers == 3);
  for (const auto id : ids) {
    CHECK(layer_font(window, id) != missing);
  }
}

// A replacement with taller letters never hides the last line of a tight text box: the box grows by
// the little it lacks. A box far too small for its text stays as it is.
void ui_missing_font_replacement_keeps_the_last_line_of_a_tight_box() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  for (const auto* file : {"oswald/Oswald-Regular.ttf", "liberation/LiberationSans-Regular.ttf"}) {
    CHECK(QFontDatabase::addApplicationFont(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/") +
                                            QString::fromLatin1(file)) >= 0);
  }
  const SettingsValueRestorer remembered(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey));
  const SettingsValueRestorer recent(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
  // Four lines of 40 px type, 48 px apart. Liberation Sans's fourth baseline fits in 174 px,
  // Oswald's taller letters put theirs a few pixels lower.
  // `picture_height`: how far down the imported picture's text reaches.
  const auto edit = [](const QString& family, int box_height, int picture_height) {
    auto document = white_document();
    auto layer = missing_font_text_layer(document, "Box", QStringLiteral("PatchyDefinitelyMissingFont844f"), 20);
    auto& metadata = layer.metadata();
    layer.set_pixels(solid_pixels(200, picture_height, patchy::PixelFormat::rgba8(), QColor(20, 20, 20)));
    layer.set_bounds(patchy::Rect{40, 20, 200, picture_height});
    metadata[patchy::kLayerMetadataText] = "One\nTwo\nThree\nFour";
    metadata[patchy::kLayerMetadataTextSize] = "40";
    metadata[patchy::kLayerMetadataTextFlow] = "box";
    metadata[patchy::kLayerMetadataTextLayoutMode] = "photoshop";
    metadata[patchy::kLayerMetadataTextBoxWidth] = "240";
    metadata[patchy::kLayerMetadataTextBoxHeight] = std::to_string(box_height);
    const auto id = document.add_layer(std::move(layer)).id();
    document.set_active_layer(id);
    MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Tight box"));
    QApplication::processEvents();
    when_dialog_visible(QStringLiteral("missingTextFontDialog"), [&family](QDialog& question) {
      auto* picker = question.findChild<QFontComboBox*>(QStringLiteral("missingTextFontPicker0"));
      const int row = picker == nullptr ? -1 : picker->findText(family, Qt::MatchExactly);
      CHECK(row >= 0);
      picker->setCurrentIndex(row);
      Q_EMIT picker->activated(row);
      answer_missing_font_question(question, true);
    });
    MainWindowTestAccess::edit_text_layer(window, id);
    process_events_for(300);
    const auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    const std::pair result{editor->property("patchy.documentTextHeight").toInt(),
                           editor->property("patchy.textHiddenLines").toBool()};
    std::printf("%s in a %d px box: %d px%s\n", family.toUtf8().constData(), box_height, result.first,
                result.second ? ", lines hidden" : "");
    return result;
  };
  const auto same = edit(QStringLiteral("Liberation Sans"), 174, 173);
  CHECK(same.first == 174 && !same.second);
  const auto taller = edit(QStringLiteral("Oswald"), 174, 173);
  CHECK(taller.first > 174 && taller.first <= 174 + 14 && !taller.second);
  const auto far_too_small = edit(QStringLiteral("Oswald"), 90, 85);
  CHECK(far_too_small.first == 90 && far_too_small.second);
  // The picture never showed the fourth line: the box hid it in the original font too.
  const auto hidden_before = edit(QStringLiteral("Oswald"), 174, 125);
  CHECK(hidden_before.first == 174 && hidden_before.second);
}

// Picking a font in the options bar for a layer whose font is missing is no question, and the row
// the list is on already can be picked too: Find Matching Font leaves the bar on its font.
void ui_missing_font_layer_takes_the_font_picked_in_the_options_bar() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const SettingsValueRestorer recent(QString::fromLatin1(patchy::ui::kFontPickerRecentFamiliesKey));
  const auto missing = QStringLiteral("PatchyDefinitelyMissingFont844d");
  auto document = white_document();
  const auto id = document.add_layer(missing_font_text_layer(document, "Headline", missing, 40)).id();
  document.set_active_layer(id);
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Bar"));
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  CHECK(combo != nullptr && combo->count() > 2);
  bool asked = false;
  QTimer watcher;
  QObject::connect(&watcher, &QTimer::timeout, [&asked] {
    if (auto* question = find_top_level_dialog(QStringLiteral("missingTextFontDialog")); question != nullptr) {
      asked = true;
      question->reject();
    }
  });
  watcher.start(20);
  const int row = combo->findText(patchy::ui::default_text_family(), Qt::MatchExactly);
  CHECK(row >= 0);
  {
    // As Use Font leaves it: the bar shows the font, the layer has its own.
    const QSignalBlocker blocker(combo);
    combo->setCurrentFont(QFont(patchy::ui::default_text_family()));
  }
  CHECK(layer_font(window, id) == missing);
  Q_EMIT combo->activated(row);
  process_events_for(100);
  CHECK(!asked && layer_font(window, id).compare(patchy::ui::default_text_family(), Qt::CaseInsensitive) == 0);
}

// A script never gets the question: the text is set in the substitute.
void ui_script_edits_text_in_a_missing_font_unasked() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document = white_document();
  const auto id = document
                      .add_layer(missing_font_text_layer(document, "Headline",
                                                         QStringLiteral("PatchyDefinitelyMissingFont844e"), 40))
                      .id();
  document.set_active_layer(id);
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Script"));
  QApplication::processEvents();
  bool asked = false;
  QTimer watcher;
  QObject::connect(&watcher, &QTimer::timeout, [&asked] {
    if (auto* question = find_top_level_dialog(QStringLiteral("missingTextFontDialog")); question != nullptr) {
      asked = true;
      question->reject();
    }
  });
  watcher.start(20);
  CHECK(patchy::test::ui::scripting_support::run_script(
      window, QStringLiteral("app.activeDocument.activeLayer.text = 'Changed'; console.log('set');")));
  process_events_for(100);
  CHECK(!asked);
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataText) == "Changed");
}

// GitHub issue 463: editing imported type whose font is missing works in the table's substitute,
// the prompt says so, and the layer keeps naming the original font until the edit is committed.
void ui_missing_font_edit_session_uses_the_table_substitute() {
  const auto substitute = helvetica_substitute_or_skip();
  const auto helvetica = QStringLiteral("Helvetica");
  auto document = white_document();
  const auto id = document.add_layer(missing_font_text_layer(document, "Headline", helvetica, 40)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Substitute Edit"));
  QApplication::processEvents();

  auto informative = std::make_shared<QString>();
  auto answered = std::make_shared<int>(0);
  const std::function<void(int)> answer = [informative, answered, &answer](int attempts) {
    QTimer::singleShot(20, [informative, answered, attempts, &answer] {
      auto* box = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
      if (box == nullptr) {
        if (attempts > 0) {
          answer(attempts - 1);
        }
        return;
      }
      ++*answered;
      *informative = prompt_font(*box);
      answer_missing_font_question(*box, true);
    });
  };
  answer(100);
  MainWindowTestAccess::edit_text_layer(window, id);
  process_events_for(300);
  CHECK(*answered == 1);
  CHECK(*informative == substitute.family);
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.documentTextFamily").toString() == substitute.face_family);
  CHECK(layer_font(window, id) == helvetica);  // nothing is stored until the commit
  send_key(*editor, Qt::Key_End);
  QTest::keyClicks(editor, QStringLiteral("s"));
  send_key(*editor, Qt::Key_Enter, Qt::KeypadModifier);
  process_events_for(200);
  CHECK(require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  CHECK(layer_font(window, id) == substitute.face_family);
}

// GitHub issue 463: text whose font is missing renders in the table's substitute (every text
// render builds its QFont here) while the font still names the family the layer asked for, so a
// re-rendered Patchy-made layer keeps "Helvetica" for a machine that has it. A font the table does
// not list keeps Qt's own fallback.
void ui_missing_font_render_uses_the_table_substitute_and_keeps_the_name() {
  const auto substitute = helvetica_substitute_or_skip();
  const auto helvetica = QStringLiteral("Helvetica");
  CHECK(patchy::ui::render_text_families_for_display_family(helvetica) == (QStringList{helvetica, substitute.family}));
  const auto font = patchy::ui::render_text_font_for_display_family(helvetica, 32, false, false, 1);
  CHECK(QFontInfo(font).family() == substitute.family);
  CHECK(patchy::ui::display_text_family_from_font(font) == helvetica);
  const auto bold = patchy::ui::render_text_font_for_display_family(helvetica, 32, true, false, 1);
  CHECK(QFontInfo(bold).family() == substitute.family && QFontInfo(bold).bold());
  CHECK(patchy::ui::render_text_families_for_display_family(kMissing) == QStringList{kMissing});
  CHECK(patchy::ui::render_text_families_for_display_family(substitute.family) == QStringList{substitute.family});
}

// GitHub issue 463: a real PSD whose type names Times (a PostScript core font Windows lacks) opens
// with an installed substitute suggested when there is one, and saving it unedited still names
// Times, so Photoshop opens it with the original font. The artifact missing_font_times.psd is the
// test file for manual checks. Registers no Times face itself: Times New Roman registered this
// early changes the faces later text tests see.
void ui_missing_font_psd_keeps_its_font_name_until_resolved() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto times = QStringLiteral("Times");
  if (patchy::ui::available_text_family_match(times).has_value()) {
    patchy::test::skip("Times is installed on this host");
  }
  if (patchy::test::visual_test_font().family().section(QLatin1Char(' '), 0, 0).size() != times.size()) {
    patchy::test::skip("the suite font's name is not five letters long (the byte rename keeps lengths)");
  }
  const auto substitutes = patchy::ui::installed_text_font_substitutes(times, QStringLiteral("Headline"));
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  ensure_artifact_dir();
  const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/missing_font_times.psd"));

  MainWindow window;
  show_window(window);
  {
    const auto bytes = psd_with_missing_font(window, QStringLiteral("Headline"), times);
    CHECK(!bytes.empty());
    if (bytes.empty()) {
      return;
    }
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    file.close();
  }

  auto seen = std::make_shared<int>(0);
  QString suggestion_text;
  QString picker_family;
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingFontName0"));
        CHECK(name != nullptr && patchy::ui::text_font_replacement_key(name->text()).startsWith(QStringLiteral("times")));
        auto* suggestion = dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion0"));
        auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo0"));
        auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck0"));
        suggestion_text = suggestion == nullptr ? QString() : suggestion->text();
        picker_family = picker == nullptr ? QString() : picker->currentFont().family();
        CHECK(check != nullptr && check->isChecked());
        save_widget_artifact("ui_missing_fonts_dialog_times_suggestion", dialog);
        dialog.reject();
      },
      seen);
  MainWindowTestAccess::open_document_path(window, path);
  process_events_for(200);
  CHECK(*seen == 1);
  if (!substitutes.empty()) {
    CHECK(picker_family == substitutes.front().family);
    // A table pair says "same character widths"; with none installed, a same-type default
    // (issue 463, Times is serif) says so.
    CHECK(suggestion_text ==
          (substitutes.front().same_type == patchy::FontClass::serif
               ? QStringLiteral("%1 (also a serif font)")
               : QStringLiteral("%1 (same character widths)"))
              .arg(substitutes.front().family));
  } else {
    CHECK(suggestion_text.isEmpty());
  }

  // Saved without an edit, the type still names Times and never the substitute.
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(MainWindowTestAccess::document(window));
  const auto reopened = patchy::psd::DocumentIo::read(bytes);
  const auto id = first_text_layer_id(reopened.layers());
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  const auto* layer = reopened.find_layer(*id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto font = layer->metadata().find(patchy::kLayerMetadataTextFont);
  CHECK(font != layer->metadata().end() &&
        patchy::ui::text_font_replacement_key(QString::fromStdString(font->second)).startsWith(QStringLiteral("times")));
  const auto& blocks = layer->unknown_psd_blocks();
  CHECK(std::ranges::any_of(blocks, [&](const auto& block) {
    return block.key == "TySh" && payload_names(block, times) &&
           !payload_names(block, QStringLiteral("Times New Roman"));
  }));
}

namespace {

// Font types (GitHub issue 463). This group is registered LAST in tests/ui/main.cpp: it registers
// a serif and a monospaced face (Georgia, Courier New) that earlier text tests must not see, since
// type in a missing serif or mono font now draws in them.
void register_same_type_test_fonts() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Georgia);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::CourierNew);
}

const QString kMissingSerif = QStringLiteral("Patchy Missing Serif");
const QString kMissingMono = QStringLiteral("Patchy Missing Mono");

// The installed same-type default for an unlisted family; skips when the host has none of that
// type registered.
patchy::ui::TextFontSubstitute same_type_substitute_or_skip(const QString& family, patchy::FontClass type) {
  CHECK(!patchy::ui::available_text_family_match(family).has_value());
  CHECK(patchy::ui::text_font_class(family) == type);
  const auto substitutes = patchy::ui::installed_text_font_substitutes(family, QStringLiteral("Headline"));
  if (substitutes.empty()) {
    patchy::test::skip("no installed font of that type on this host");
  }
  CHECK(substitutes.front().same_type == type && substitutes.front().match == patchy::FontSubstituteMatch::lookalike);
  return substitutes.front();
}

// Accepts the missing-font prompt once it appears and keeps the font its list starts on.
void accept_missing_font_prompt_keeping_text(std::shared_ptr<QString> informative, std::shared_ptr<int> answered,
                                            int attempts = 100) {
  QTimer::singleShot(20, [informative, answered, attempts] {
    auto* box = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    if (box == nullptr) {
      if (attempts > 0) {
        accept_missing_font_prompt_keeping_text(informative, answered, attempts - 1);
      }
      return;
    }
    ++*answered;
    *informative = prompt_font(*box);
    answer_missing_font_question(*box, true);
  });
}

// GitHub issue 463: a missing font the table does not list gets an installed font of the same type
// (serif, sans-serif, monospaced) in Resolve Missing Fonts, with a line saying so; rows stay
// ticked, and a font whose type nothing states keeps Qt's fallback with no line.
void ui_missing_fonts_dialog_offers_a_same_type_default_for_unlisted_fonts() {
  register_same_type_test_fonts();
  const auto serif = same_type_substitute_or_skip(kMissingSerif, patchy::FontClass::serif);
  const auto mono = same_type_substitute_or_skip(kMissingMono, patchy::FontClass::mono);
#if defined(Q_OS_WIN)
  // Consolas is never registered in the suite, Times New Roman only by the SVG tests: the next
  // defaults answer when it is absent.
  CHECK(serif.family == QStringLiteral("Times New Roman") || serif.family == QStringLiteral("Georgia"));
  CHECK(mono.family == QStringLiteral("Courier New"));
#endif
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  auto document = white_document();
  const auto serif_id = document.add_layer(missing_font_text_layer(document, "Serif", kMissingSerif, 20)).id();
  document.add_layer(missing_font_text_layer(document, "Mono", kMissingMono, 70));
  document.add_layer(missing_font_text_layer(document, "Other", kMissing, 120));

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Font Types"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto check_row = [&dialog](const QString& family, const QString& expected_family,
                                         const QString& expected_line) {
          const auto row = missing_font_row(dialog, family);
          CHECK(row >= 0);
          auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(row));
          auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(
              QStringLiteral("missingFontReplacementCombo%1").arg(row));
          // FontMatch does not know these names, so the row says so before the default it starts on.
          auto* line = dialog.findChild<QLabel*>(QStringLiteral("missingFontMatchStatus%1").arg(row));
          CHECK(check != nullptr && check->isChecked());
          CHECK(picker != nullptr && picker->currentFont().family() == expected_family);
          CHECK(line != nullptr && line->text() == QStringLiteral("Does not know this font\n") + expected_line);
        };
        check_row(kMissingSerif, serif.family, QStringLiteral("Starting on %1 (also a serif font)").arg(serif.family));
        check_row(kMissingMono, mono.family,
                  QStringLiteral("Starting on %1 (also a monospaced font)").arg(mono.family));
        const auto other_row = missing_font_row(dialog, kMissing);
        CHECK(other_row >= 0);
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion%1").arg(other_row)) == nullptr);
        save_widget_artifact("ui_missing_fonts_dialog_same_type", dialog);
        dialog.reject();
      },
      seen);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(layer_font(window, serif_id) == kMissingSerif);
}

// GitHub issue 463: the same-type default also draws Patchy's own type in a missing unlisted font
// (keeping its name) and is what an edit session moves onto; the prompt names it, and Escape
// leaves the font.
void ui_missing_font_same_type_default_reaches_edit_and_render() {
  register_same_type_test_fonts();
  const auto serif = same_type_substitute_or_skip(kMissingSerif, patchy::FontClass::serif);
  const auto mono = same_type_substitute_or_skip(kMissingMono, patchy::FontClass::mono);
  CHECK(patchy::ui::render_text_families_for_display_family(kMissingSerif) ==
        (QStringList{kMissingSerif, serif.family}));
  const auto font = patchy::ui::render_text_font_for_display_family(kMissingSerif, 32, false, false, 1);
  CHECK(QFontInfo(font).family() == serif.family);
  CHECK(patchy::ui::display_text_family_from_font(font) == kMissingSerif);
  CHECK(patchy::ui::render_text_families_for_display_family(kMissing) == QStringList{kMissing});

  auto document = white_document();
  const auto id = document.add_layer(missing_font_text_layer(document, "Headline", kMissingMono, 40)).id();
  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Mono Edit"));
  QApplication::processEvents();

  auto informative = std::make_shared<QString>();
  auto answered = std::make_shared<int>(0);
  accept_missing_font_prompt_keeping_text(informative, answered);
  MainWindowTestAccess::edit_text_layer(window, id);
  process_events_for(300);
  CHECK(*answered == 1);
  CHECK(*informative == mono.family);
  auto* editor = require_canvas(window)->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor != nullptr) {
    CHECK(editor->property("patchy.documentTextFamily").toString() == mono.family);
    send_key(*editor, Qt::Key_Escape);
  }
  process_events_for(150);
  CHECK(layer_font(window, id) == kMissingMono);
}

// GitHub issue 463: real PSDs whose type names an unlisted serif and an unlisted monospaced font
// (Calibri renamed in the bytes to "MySerif" and "AnyMono") open with a same-type suggestion. The
// artifacts missing_font_myserif.psd and missing_font_anymono.psd are the manual test files.
void ui_missing_font_type_psds_suggest_a_same_type_font() {
  register_same_type_test_fonts();
  const auto source = QStringLiteral("Calibri");
  if (!patchy::ui::available_text_family_match(source).has_value()) {
    patchy::test::skip("Calibri (the source face the byte rename needs) is not registered on this host");
  }
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  ensure_artifact_dir();
  MainWindow window;
  show_window(window);
  struct Case {
    QString stem;
    patchy::FontClass type;
    QString line;
  };
  for (const auto& item : {Case{QStringLiteral("MySerif"), patchy::FontClass::serif, QStringLiteral("serif")},
                           Case{QStringLiteral("AnyMono"), patchy::FontClass::mono, QStringLiteral("monospaced")}}) {
    const auto substitute = same_type_substitute_or_skip(item.stem, item.type);
    const auto path = QDir::current().absoluteFilePath(
        QStringLiteral("test-artifacts/missing_font_%1.psd").arg(item.stem.toLower()));
    {
      const auto bytes = psd_with_missing_font(window, QStringLiteral("Headline"), item.stem, source);
      CHECK(!bytes.empty());
      if (bytes.empty()) {
        return;
      }
      QFile file(path);
      CHECK(file.open(QIODevice::WriteOnly));
      file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
      file.close();
    }
    auto seen = std::make_shared<int>(0);
    QString line_text;
    const auto artifact = QStringLiteral("ui_missing_fonts_dialog_%1_psd").arg(item.stem.toLower()).toStdString();
    handle_missing_fonts_dialog(
        [&line_text, artifact](QDialog& dialog) {
          // FontMatch does not know these names: its line comes first, then the same-type default.
          auto* line = dialog.findChild<QLabel*>(QStringLiteral("missingFontMatchStatus0"));
          line_text = line == nullptr ? QString() : line->text();
          save_widget_artifact(artifact, dialog);
          dialog.reject();
        },
        seen);
    MainWindowTestAccess::open_document_path(window, path);
    process_events_for(200);
    CHECK(*seen == 1);
    CHECK(line_text == QStringLiteral("Does not know this font\nStarting on %1 (also a %2 font)")
                           .arg(substitute.family, item.line));
  }
}

// GitHub issue 463, Linux: the user's fontconfig names the type of fonts its rules know
// (45-latin.conf) and orders the installed families of each type. A family no rule names gets
// only fontconfig's catch-all sans-serif, which Patchy does not take as the font's type.
void ui_fontconfig_font_types_follow_the_system_rules() {
#if !defined(PATCHY_HAVE_FONTCONFIG_QUERY)
  patchy::test::skip("fontconfig is asked on Linux only");
#else
  const auto unknown = patchy::ui::fontconfig_font_class("PatchyDefinitelyMissingFont123456");
  if (!unknown.has_value()) {
    patchy::test::skip("libfontconfig could not be loaded");
  }
  CHECK(!unknown->definite);
  CHECK(patchy::ui::text_font_class(QStringLiteral("PatchyDefinitelyMissingFont123456")) ==
        patchy::FontClass::unknown);
  for (const auto type : {patchy::FontClass::serif, patchy::FontClass::sans, patchy::FontClass::mono}) {
    const auto families = patchy::ui::fontconfig_families_for_class(type);
    CHECK(!families.empty());
    CHECK(families == patchy::ui::fontconfig_families_for_class(type));  // cached, same order
  }
  CHECK(patchy::ui::fontconfig_families_for_class(patchy::FontClass::unknown).empty());
  // Constantia is serif in 45-latin.conf, and neither the table nor its name says so.
  const auto constantia = patchy::ui::fontconfig_font_class("Constantia");
  CHECK(constantia.has_value());
  if (constantia.has_value() && constantia->definite) {
    CHECK(constantia->font_class == patchy::FontClass::serif);
    CHECK(patchy::ui::text_font_class(QStringLiteral("Constantia")) == patchy::FontClass::serif);
  }
  const auto consolas = patchy::ui::fontconfig_font_class("Consolas");
  CHECK(consolas.has_value() && consolas->definite && consolas->font_class == patchy::FontClass::mono);
#endif
}


// CONC-02: the editable-PDF save worker resolves text fonts while the GUI thread may reset
// the font caches (fontDatabaseChanged). A worker hammers the name-table index and the
// writing-system coverage set while the GUI thread fires the signal and looks up too: no
// crash, and every answer matches a quiet lookup.
void ui_font_caches_stay_consistent_across_threads_while_the_database_changes() {
  QStringList names;
  for (const auto& family : QFontDatabase::families()) {
    names.push_back(family);
    if (names.size() == 6) {
      break;
    }
  }
  CHECK(!names.isEmpty());
  names.push_back(kMissing);
  const auto same = [](const std::optional<patchy::ui::FontFaceNameMatch>& lhs,
                       const std::optional<patchy::ui::FontFaceNameMatch>& rhs) {
    return lhs.has_value() == rhs.has_value() &&
           (!lhs.has_value() || (lhs->family == rhs->family && lhs->style == rhs->style));
  };
  // Latin, Japanese and Thai: the coverage set is asked for each writing system.
  const auto sample = QStringLiteral("Aaéあก");
  std::vector<std::optional<patchy::ui::FontFaceNameMatch>> expected_faces;
  QStringList expected_substitutes;
  for (const auto& name : names) {
    expected_faces.push_back(patchy::ui::font_face_for_name_table_name(name));
    expected_substitutes.push_back(patchy::ui::substituted_text_family(name, sample));
  }

  std::atomic<bool> stop{false};
  std::atomic<int> rounds{0};
  std::atomic<int> mismatches{0};
  std::thread worker([&] {
    while (!stop.load()) {
      for (qsizetype i = 0; i < names.size(); ++i) {
        if (!same(patchy::ui::font_face_for_name_table_name(names[i]), expected_faces[static_cast<std::size_t>(i)]) ||
            patchy::ui::substituted_text_family(names[i], sample) != expected_substitutes[i]) {
          ++mismatches;
        }
      }
      ++rounds;
    }
  });
  QElapsedTimer clock;
  clock.start();
  int signals_fired = 0;
  while ((clock.elapsed() < 1500 || rounds.load() < 20) && clock.elapsed() < 20000) {
    Q_EMIT qGuiApp->fontDatabaseChanged();
    ++signals_fired;
    const auto i = signals_fired % names.size();
    if (!same(patchy::ui::font_face_for_name_table_name(names[i]), expected_faces[static_cast<std::size_t>(i)])) {
      ++mismatches;
    }
    QApplication::processEvents();
    // One reset per worker round: a reset per GUI lookup made the worker rebuild the
    // index on nearly every call on a host with many fonts (Linux fontconfig), so it
    // finished too few rounds. The next reset still lands while that round runs.
    const int seen = rounds.load();
    while (rounds.load() == seen && clock.elapsed() < 20000) {
      std::this_thread::yield();
    }
  }
  stop.store(true);
  worker.join();
  CHECK(rounds.load() >= 20);
  CHECK(mismatches.load() == 0);
}

// GitHub issue 692: a replacement picked in Resolve Missing Fonts is remembered, so the next
// document with the same missing font starts on it and says so. Accepting it again counts once
// more, and going back to the built-in recommendation becomes the new last pick.
void ui_missing_fonts_dialog_remembers_the_replacement_chosen() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const auto missing = screenshot_missing_font();
  const auto families = latin_text_families();
  if (families.size() < 2) {
    patchy::test::skip("fewer than two Latin font families on this host");
  }

  MainWindow window;
  show_window(window);
  const auto add_document = [&](const QString& title) {
    auto document = white_document();
    const auto id = document.add_layer(missing_font_text_layer(document, "Headline", missing, 40)).id();
    window.add_document_session(std::move(document), title);
    QApplication::processEvents();
    return id;
  };
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  const auto run_dialog = [&](const std::function<void(QDialog&, const MissingFontRow&)>& act) {
    auto seen = std::make_shared<int>(0);
    handle_missing_fonts_dialog(
        [&](QDialog& dialog) {
          const auto row = missing_font_row_widgets(dialog, missing);
          CHECK(row.check != nullptr && row.picker != nullptr && row.resolve != nullptr);
          if (row.check == nullptr || row.picker == nullptr || row.resolve == nullptr) {
            dialog.reject();
            return;
          }
          act(dialog, row);
        },
        seen);
    action->trigger();
    process_events_for(200);
    CHECK(*seen == 1);
  };
  const auto remembered = [&missing] { return patchy::ui::remembered_font_replacements(missing); };

  // Nothing remembered: the row starts on the built-in recommendation. Another font is picked.
  const auto first_id = add_document(QStringLiteral("First"));
  QString recommended;
  QString pick;
  run_dialog([&](QDialog&, const MissingFontRow& row) {
    CHECK(row.chosen_before == nullptr);
    recommended = row.picker->currentFont().family();
    for (const auto& family : families) {
      if (family.compare(recommended, Qt::CaseInsensitive) != 0) {
        pick = family;
        break;
      }
    }
    row.picker->setCurrentFont(QFont(pick));
    row.resolve->click();
  });
  std::fprintf(stderr, "  recommended '%s', picked '%s', layer became '%s'\n", qPrintable(recommended),
               qPrintable(pick), qPrintable(layer_font(window, first_id)));
  CHECK(!pick.isEmpty() && layer_font(window, first_id) == pick);
  CHECK(remembered().size() == 1U);
  if (remembered().size() == 1U) {
    CHECK(remembered().front().family == pick && remembered().front().count == 1);
  }

  // Another document: the row starts on the font chosen before and says so, in place of the
  // "Suggested" line, and the picker lists it under "Chosen before". Resolving it again counts.
  const auto second_id = add_document(QStringLiteral("Second"));
  run_dialog([&](QDialog& dialog, const MissingFontRow& row) {
    CHECK(row.check->isChecked() && row.picker->isEnabled());
    CHECK(row.picker->currentFont().family() == pick);
    CHECK(row.chosen_before != nullptr &&
          row.chosen_before->text() == QString(pick));
    CHECK(row.suggestion == nullptr);
    save_widget_artifact("ui_missing_fonts_dialog_remembered_pick", dialog);
    const auto sections = picker_extra_sections(*row.picker);
    CHECK(!sections.empty());
    if (!sections.empty()) {
      CHECK(sections.front().title == QStringLiteral("Chosen before"));
      CHECK(sections.front().families == QStringList{pick});
    }
    row.resolve->click();
  });
  CHECK(layer_font(window, second_id) == pick);
  CHECK(remembered().size() == 1U);
  if (remembered().size() == 1U) {
    CHECK(remembered().front().family == pick && remembered().front().count == 2);
  }

  // Going back to the recommendation is a choice too once the font has remembered picks.
  const auto third_id = add_document(QStringLiteral("Third"));
  run_dialog([&](QDialog&, const MissingFontRow& row) {
    row.picker->setCurrentFont(QFont(recommended));
    row.resolve->click();
  });
  CHECK(layer_font(window, third_id) == recommended);
  CHECK(remembered().size() == 2U);
  if (remembered().size() == 2U) {
    CHECK(remembered().front().family == recommended && remembered().front().count == 1);
    CHECK(remembered().back().family == pick && remembered().back().count == 2);
  }

  // The next row starts on the last pick; the section lists the font chosen more often first.
  const auto fourth_id = add_document(QStringLiteral("Fourth"));
  run_dialog([&](QDialog& dialog, const MissingFontRow& row) {
    CHECK(row.picker->currentFont().family() == recommended);
    CHECK(row.chosen_before != nullptr &&
          row.chosen_before->text() == QString(recommended));
    const auto sections = picker_extra_sections(*row.picker);
    CHECK(!sections.empty());
    if (!sections.empty()) {
      CHECK(sections.front().families == (QStringList{pick, recommended}));
    }
    dialog.reject();
  });
  CHECK(layer_font(window, fourth_id) == missing);
  CHECK(remembered().size() == 2U);  // Cancel records nothing
}

// GitHub issue 692: a remembered font that is no longer installed is skipped. An older pick that is
// installed answers instead; with none, the row keeps its built-in recommendation and says nothing
// about an earlier choice.
void ui_missing_fonts_dialog_skips_a_remembered_font_that_is_not_installed() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const auto gone = QStringLiteral("Patchy Not Installed 692");
  CHECK(!patchy::ui::available_text_family_match(gone).has_value());
  const auto families = latin_text_families();
  if (families.isEmpty()) {
    patchy::test::skip("no Latin font family on this host");
  }
  const auto older = families.back();
  patchy::ui::record_font_replacement(kMissing, older);
  patchy::ui::record_font_replacement(kMissing, gone);  // the last pick
  patchy::ui::record_font_replacement(kOtherMissing, gone);
  auto document = white_document();
  document.add_layer(missing_font_text_layer(document, "Headline", kMissing, 20));
  document.add_layer(missing_font_text_layer(document, "Caption", kOtherMissing, 80));

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Skips"));
  QApplication::processEvents();
  // What the second row starts on with nothing usable remembered.
  QString other_recommended;
  {
    const ReplacementMemoryReset nothing_remembered;
    auto seen = std::make_shared<int>(0);
    handle_missing_fonts_dialog(
        [&](QDialog& dialog) {
          const auto row = missing_font_row_widgets(dialog, kOtherMissing);
          other_recommended = row.picker == nullptr ? QString() : row.picker->currentFont().family();
          dialog.reject();
        },
        seen);
    window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"))->trigger();
    process_events_for(200);
    CHECK(*seen == 1);
  }
  CHECK(patchy::ui::remembered_font_replacements(kMissing).size() == 2U);  // the inner reset restored them

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto row = missing_font_row_widgets(dialog, kMissing);
        const auto other = missing_font_row_widgets(dialog, kOtherMissing);
        CHECK(row.picker != nullptr && other.picker != nullptr);
        if (row.picker == nullptr || other.picker == nullptr) {
          dialog.reject();
          return;
        }
        CHECK(row.picker->currentFont().family() == older);
        CHECK(row.chosen_before != nullptr &&
              row.chosen_before->text() == QString(older));
        const auto sections = picker_extra_sections(*row.picker);
        CHECK(!sections.empty());
        if (!sections.empty()) {
          CHECK(sections.front().title == QStringLiteral("Chosen before"));
          CHECK(sections.front().families == QStringList{older});  // never the font that is gone
        }
        CHECK(other.picker->currentFont().family() == other_recommended);
        CHECK(other.chosen_before == nullptr);
        for (const auto& section : picker_extra_sections(*other.picker)) {
          CHECK(section.title != QStringLiteral("Chosen before"));
        }
        dialog.reject();
      },
      seen);
  window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"))->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
}

// GitHub issue 692: the picker's "Chosen before" section lists the remembered fonts most often
// chosen first (the most recent first among equals), while the row starts on the one chosen last;
// "Suggested" follows with every built-in candidate that is not already listed, each with its reason.
void ui_missing_fonts_picker_orders_chosen_before_by_count() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const auto missing = screenshot_missing_font();
  const auto text = QStringLiteral("Headline");
  QStringList candidates;
  for (const auto& substitute : patchy::ui::installed_text_font_substitutes(missing, text)) {
    candidates.append(substitute.family);
  }
  QStringList others;
  for (const auto& family : latin_text_families()) {
    if (!candidates.contains(family, Qt::CaseInsensitive)) {
      others.append(family);
    }
  }
  if (others.size() < 2) {
    patchy::test::skip("fewer than two Latin font families beside the suggested ones on this host");
  }
  const auto often = others.at(0);
  const auto once = others.at(1);
  std::fprintf(stderr, "  chosen often '%s', once '%s'; candidates: %s\n", qPrintable(often), qPrintable(once),
               qPrintable(candidates.join(QStringLiteral(", "))));
  patchy::ui::record_font_replacement(missing, once);
  patchy::ui::record_font_replacement(missing, often);
  patchy::ui::record_font_replacement(missing, often);

  MainWindow window;
  show_window(window);
  auto document = white_document();
  document.add_layer(missing_font_text_layer(document, "Headline", missing, 40));
  window.add_document_session(std::move(document), QStringLiteral("Chosen Before"));
  QApplication::processEvents();
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  const auto check_dialog = [&](const QString& starts_on, const QStringList& chosen_order, bool capture) {
    auto seen = std::make_shared<int>(0);
    handle_missing_fonts_dialog(
        [&](QDialog& dialog) {
          const auto row = missing_font_row_widgets(dialog, missing);
          CHECK(row.picker != nullptr);
          if (row.picker == nullptr) {
            dialog.reject();
            return;
          }
          CHECK(row.picker->currentFont().family() == starts_on);
          CHECK(row.chosen_before != nullptr &&
                row.chosen_before->text() == QString(starts_on));
          if (capture) {
            save_widget_artifact("ui_missing_fonts_dialog_chosen_before", dialog);
          }
          const auto sections = picker_extra_sections(*row.picker, capture ? "ui_missing_fonts_picker_sections" : nullptr);
          for (const auto& section : sections) {
            std::fprintf(stderr, "  section '%s': %s\n", qPrintable(section.title),
                         qPrintable(section.families.join(QStringLiteral(", "))));
          }
          CHECK(sections.size() == (candidates.isEmpty() ? 1U : 2U));
          if (!sections.empty()) {
            CHECK(sections.front().title == QStringLiteral("Chosen before"));
            CHECK(sections.front().families == chosen_order);
          }
          if (sections.size() == 2U) {
            CHECK(sections.back().title == QStringLiteral("Suggested"));
            CHECK(sections.back().families == candidates);
            for (const auto& note : sections.back().notes) {
              CHECK(!note.isEmpty());
            }
          }
          dialog.reject();
        },
        seen);
    action->trigger();
    process_events_for(200);
    CHECK(*seen == 1);
  };
  check_dialog(often, {often, once}, true);
  // Equal counts: the font chosen more recently comes first.
  patchy::ui::record_font_replacement(missing, once);
  check_dialog(once, {once, often}, false);
}

// GitHub issue 692: the "Suggested" section names every installed candidate with its reason and
// leaves out the fonts "Chosen before" already lists; a candidate that is not installed and a
// section with nothing to show are dropped. Rows are built by hand so every reason is covered on
// any host.
void ui_missing_fonts_picker_suggests_every_candidate_with_its_reason() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto families = latin_text_families();
  if (families.size() < 2) {
    patchy::test::skip("fewer than two Latin font families on this host");
  }
  const auto first = families.at(0);
  const auto second = families.at(1);
  const auto gone = QStringLiteral("Patchy Not Installed 692");
  using patchy::FontClass;
  using patchy::ui::MissingFontCandidate;
  using patchy::ui::MissingFontEntry;
  using patchy::ui::MissingFontSuggestion;
  const auto entry = [&](const QString& family, std::vector<MissingFontCandidate> candidates, QStringList chosen) {
    MissingFontEntry row{family, false, 1, first};
    row.recommended = first;
    row.candidates = std::move(candidates);
    row.chosen_before_families = std::move(chosen);
    return row;
  };
  auto newer_release_entry = entry(QStringLiteral("Patchy Reasons Newer"),
                                   {{first, MissingFontSuggestion::newer_release, FontClass::unknown},
                                    {second, MissingFontSuggestion::lookalike, FontClass::unknown}},
                                   {});
  newer_release_entry.suggestion = MissingFontSuggestion::newer_release;
  const std::vector<MissingFontEntry> fonts{
      entry(QStringLiteral("Patchy Reasons Table"),
            {{first, MissingFontSuggestion::metric, FontClass::unknown},
             {gone, MissingFontSuggestion::metric, FontClass::unknown},
             {second, MissingFontSuggestion::lookalike, FontClass::unknown}},
            {}),
      entry(QStringLiteral("Patchy Reasons Serif"), {{first, MissingFontSuggestion::same_type, FontClass::serif}},
            {second, gone}),
      entry(QStringLiteral("Patchy Reasons Sans"), {{first, MissingFontSuggestion::same_type, FontClass::sans}},
            {first}),
      entry(QStringLiteral("Patchy Reasons Mono"), {{first, MissingFontSuggestion::same_type, FontClass::mono}}, {}),
      entry(QStringLiteral("Patchy Reasons None"), {}, {}),
      // GitHub issue 774 follow-up: a later release of the same design, with its own reason.
      newer_release_entry,
  };

  MainWindow window;
  show_window(window);
  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto sections_of = [&dialog](int row) {
          auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(
              QStringLiteral("missingFontReplacementCombo%1").arg(row));
          CHECK(picker != nullptr);
          return picker == nullptr ? std::vector<PickerSection>{} : picker_extra_sections(*picker);
        };
        const auto table = sections_of(0);
        CHECK(table.size() == 1U);
        if (table.size() == 1U) {
          CHECK(table.front().title == QStringLiteral("Suggested"));
          CHECK(table.front().families == (QStringList{first, second}));
          CHECK(table.front().notes ==
                (QStringList{QStringLiteral("same character widths"), QStringLiteral("similar design")}));
        }
        const auto serif = sections_of(1);
        CHECK(serif.size() == 2U);
        if (serif.size() == 2U) {
          CHECK(serif.front().title == QStringLiteral("Chosen before"));
          CHECK(serif.front().families == QStringList{second});
          CHECK(serif.front().notes == QStringList{QString()});
          CHECK(serif.back().title == QStringLiteral("Suggested"));
          CHECK(serif.back().families == QStringList{first});
          CHECK(serif.back().notes == QStringList{QStringLiteral("also a serif font")});
        }
        // The only candidate was chosen before: it is listed once, and "Suggested" has no header.
        const auto sans = sections_of(2);
        CHECK(sans.size() == 1U);
        if (sans.size() == 1U) {
          CHECK(sans.front().title == QStringLiteral("Chosen before"));
          CHECK(sans.front().families == QStringList{first});
        }
        const auto mono = sections_of(3);
        CHECK(mono.size() == 1U);
        if (mono.size() == 1U) {
          CHECK(mono.front().notes == QStringList{QStringLiteral("also a monospaced font")});
        }
        CHECK(sections_of(4).empty());
        const auto newer = sections_of(5);
        CHECK(newer.size() == 1U);
        if (newer.size() == 1U) {
          CHECK(newer.front().families == (QStringList{first, second}));
          CHECK(newer.front().notes ==
                (QStringList{QStringLiteral("same design, newer release"), QStringLiteral("similar design")}));
        }
        // The row's line under the name gives the same reason; a row with no built-in suggestion has none.
        auto* newer_line = dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion5"));
        CHECK(newer_line != nullptr &&
              newer_line->text() == QStringLiteral("%1 (same design, newer release)").arg(first));
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion0")) == nullptr);
        dialog.reject();
      },
      seen);
  static_cast<void>(patchy::ui::run_missing_fonts_dialog(&window, fonts, true));
  process_events_for(100);
  CHECK(*seen == 1);

  // The sans reason, which the row above never shows.
  const std::vector<MissingFontEntry> sans_only{
      entry(QStringLiteral("Patchy Reasons Sans"), {{first, MissingFontSuggestion::same_type, FontClass::sans}}, {})};
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo0"));
        CHECK(picker != nullptr);
        if (picker != nullptr) {
          const auto sections = picker_extra_sections(*picker);
          CHECK(sections.size() == 1U);
          if (sections.size() == 1U) {
            CHECK(sections.front().notes == QStringList{QStringLiteral("also a sans-serif font")});
          }
        }
        dialog.reject();
      },
      seen);
  static_cast<void>(patchy::ui::run_missing_fonts_dialog(&window, sans_only, true));
  process_events_for(100);
  CHECK(*seen == 2);
}

// GitHub issue 692: Type > Replace All Missing Fonts takes the replacement chosen in the dialog
// before, for a symbol font too (its pick was made by hand), and never changes what is remembered.
void ui_replace_all_missing_fonts_uses_the_remembered_replacement() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const auto dingbats = QStringLiteral("Patchy Missing Dingbats");
  CHECK(patchy::ui::text_font_class(dingbats) == patchy::FontClass::symbol);
  const auto fallback = patchy::ui::default_text_family();
  QString pick;
  for (const auto& family : latin_text_families()) {
    if (family.compare(fallback, Qt::CaseInsensitive) != 0) {
      pick = family;
      break;
    }
  }
  if (pick.isEmpty()) {
    patchy::test::skip("no Latin font family beside the default one on this host");
  }
  patchy::ui::record_font_replacement(kMissing, pick);
  patchy::ui::record_font_replacement(dingbats, pick);
  auto document = white_document();
  const auto remembered_id = document.add_layer(missing_font_text_layer(document, "Headline", kMissing, 20)).id();
  const auto other_id = document.add_layer(missing_font_text_layer(document, "Caption", kOtherMissing, 70)).id();
  const auto symbol_id = document.add_layer(missing_font_text_layer(document, "JKL", dingbats, 120)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Replace All Remembered"));
  QApplication::processEvents();

  // The dialog first: the symbol font's row starts ticked on the font chosen before, with that
  // line in place of the "no installed font has the same symbols" note.
  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto row = missing_font_row_widgets(dialog, dingbats);
        CHECK(row.check != nullptr && row.check->isChecked());
        CHECK(row.picker != nullptr && row.picker->isEnabled() && row.picker->currentFont().family() == pick);
        CHECK(row.chosen_before != nullptr &&
              row.chosen_before->text() == QString(pick));
        CHECK(row.no_symbol_match == nullptr);
        dialog.reject();
      },
      seen);
  window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"))->trigger();
  process_events_for(200);
  CHECK(*seen == 1);

  trigger_type_action(window, "typeReplaceAllMissingFontsAction");
  CHECK(layer_font(window, remembered_id) == pick);
  CHECK(layer_font(window, symbol_id) == pick);
  CHECK(layer_font(window, other_id) == fallback);  // nothing remembered: the default, as before
  CHECK(!status_message(window).contains(QStringLiteral("symbol font")));
  // Read, never written.
  for (const auto& family : {kMissing, dingbats}) {
    const auto remembered = patchy::ui::remembered_font_replacements(family);
    CHECK(remembered.size() == 1U);
    if (remembered.size() == 1U) {
      CHECK(remembered.front().family == pick && remembered.front().count == 1);
    }
  }
  CHECK(patchy::ui::remembered_font_replacements(kOtherMissing).empty());
}

// GitHub issue 692: only a choice is remembered. Resolving a row left on its built-in
// recommendation records nothing (so it keeps its "Suggested" line), an unticked row records
// nothing whatever its picker shows, and neither does Cancel.
void ui_missing_fonts_untouched_suggestion_and_cancel_remember_nothing() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const auto families = latin_text_families();
  if (families.size() < 2) {
    patchy::test::skip("fewer than two Latin font families on this host");
  }
  const auto stored = [] {
    return patchy::ui::app_settings().contains(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey));
  };

  MainWindow window;
  show_window(window);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  const auto add_document = [&] {
    auto document = white_document();
    const auto id = document.add_layer(missing_font_text_layer(document, "Headline", kMissing, 20)).id();
    document.add_layer(missing_font_text_layer(document, "Caption", kOtherMissing, 80));
    window.add_document_session(std::move(document), QStringLiteral("Nothing Remembered"));
    QApplication::processEvents();
    return id;
  };
  const auto other_than = [&families](const QString& family) {
    for (const auto& candidate : families) {
      if (candidate.compare(family, Qt::CaseInsensitive) != 0) {
        return candidate;
      }
    }
    return QString();
  };
  const auto run_dialog = [&](const std::function<void(QDialog&, const MissingFontRow&, const MissingFontRow&)>& act) {
    auto seen = std::make_shared<int>(0);
    handle_missing_fonts_dialog(
        [&](QDialog& dialog) {
          const auto row = missing_font_row_widgets(dialog, kMissing);
          const auto other = missing_font_row_widgets(dialog, kOtherMissing);
          CHECK(row.picker != nullptr && other.picker != nullptr && other.check != nullptr && row.resolve != nullptr);
          if (row.picker == nullptr || other.picker == nullptr || other.check == nullptr || row.resolve == nullptr) {
            dialog.reject();
            return;
          }
          act(dialog, row, other);
        },
        seen);
    action->trigger();
    process_events_for(200);
    CHECK(*seen == 1);
  };

  // Untouched and resolved; the other row is unticked after its picker moved.
  const auto first_id = add_document();
  QString recommended;
  run_dialog([&](QDialog&, const MissingFontRow& row, const MissingFontRow& other) {
    recommended = row.picker->currentFont().family();
    other.picker->setCurrentFont(QFont(other_than(other.picker->currentFont().family())));
    other.check->setChecked(false);
    row.resolve->click();
  });
  CHECK(!recommended.isEmpty() && layer_font(window, first_id) == recommended);
  CHECK(!stored());

  // A changed picker, then Cancel.
  const auto second_id = add_document();
  run_dialog([&](QDialog& dialog, const MissingFontRow& row, const MissingFontRow&) {
    CHECK(row.chosen_before == nullptr);  // the untouched resolve above left no memory
    CHECK(row.picker->currentFont().family() == recommended);
    row.picker->setCurrentFont(QFont(other_than(recommended)));
    dialog.reject();
  });
  CHECK(layer_font(window, second_id) == kMissing);
  CHECK(!stored());
}

// GitHub issue 692: the store behind the remembered replacements counts repeats, keeps the most
// recent pick first, shares one entry between spellings of a font, stays inside its caps and
// reads a damaged value as empty.
void ui_missing_font_replacement_memory_counts_orders_and_caps() {
  const ReplacementMemoryReset memory;
  using patchy::ui::record_font_replacement;
  using patchy::ui::remembered_font_replacements;
  const auto font = QStringLiteral("Patchy Memory Font");
  CHECK(remembered_font_replacements(font).empty());
  record_font_replacement(font, QStringLiteral("Alpha"));
  record_font_replacement(font, QStringLiteral("Beta"));
  record_font_replacement(QStringLiteral("PatchyMemoryFont"), QStringLiteral("alpha"));  // same font, same family
  record_font_replacement(font, QString());                                             // ignored
  record_font_replacement(QString(), QStringLiteral("Alpha"));                          // ignored
  auto picks = remembered_font_replacements(font);
  CHECK(picks.size() == 2U);
  if (picks.size() == 2U) {
    CHECK(picks.front().family.compare(QStringLiteral("Alpha"), Qt::CaseInsensitive) == 0 && picks.front().count == 2);
    CHECK(picks.back().family == QStringLiteral("Beta") && picks.back().count == 1);
  }
  record_font_replacement(font, QStringLiteral("Beta"));  // 2 and 2: the more recent first
  picks = patchy::ui::remembered_font_replacements_by_count(font);
  CHECK(picks.size() == 2U && picks.front().family == QStringLiteral("Beta"));
  record_font_replacement(font, QStringLiteral("Gamma"));  // the last pick, chosen least often
  CHECK(remembered_font_replacements(font).front().family == QStringLiteral("Gamma"));
  CHECK(patchy::ui::remembered_font_replacements_by_count(font).back().family == QStringLiteral("Gamma"));

  // Per font: the families chosen longest ago go first.
  for (int n = 0; n < patchy::ui::kMaxRememberedReplacementsPerFont + 3; ++n) {
    record_font_replacement(font, QStringLiteral("Filler %1").arg(n));
  }
  picks = remembered_font_replacements(font);
  CHECK(static_cast<int>(picks.size()) == patchy::ui::kMaxRememberedReplacementsPerFont);
  CHECK(picks.front().family ==
        QStringLiteral("Filler %1").arg(patchy::ui::kMaxRememberedReplacementsPerFont + 2));
  CHECK(std::ranges::none_of(picks, [](const auto& pick) { return pick.family == QStringLiteral("Gamma"); }));

  // Across fonts: the font resolved longest ago goes first.
  for (int n = 0; n < patchy::ui::kMaxRememberedReplacementFonts + 2; ++n) {
    record_font_replacement(QStringLiteral("Patchy Cap Font %1").arg(n), QStringLiteral("Alpha"));
  }
  CHECK(remembered_font_replacements(font).empty());
  CHECK(remembered_font_replacements(QStringLiteral("Patchy Cap Font 0")).empty());
  CHECK(remembered_font_replacements(QStringLiteral("Patchy Cap Font 2")).size() == 1U);
  CHECK(remembered_font_replacements(
            QStringLiteral("Patchy Cap Font %1").arg(patchy::ui::kMaxRememberedReplacementFonts + 1))
            .size() == 1U);

  // A damaged value reads as nothing remembered, and the next choice starts over.
  patchy::ui::app_settings().setValue(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey),
                                      QStringLiteral("{not json"));
  CHECK(remembered_font_replacements(QStringLiteral("Patchy Cap Font 2")).empty());
  record_font_replacement(font, QStringLiteral("Alpha"));
  CHECK(remembered_font_replacements(font).size() == 1U);
  patchy::ui::clear_remembered_font_replacements();
  CHECK(remembered_font_replacements(font).empty());
}

// The open popup of `picker` and its list (GitHub issue 692 follow-up); null when it did not open.
std::pair<QWidget*, QListView*> open_missing_font_picker(patchy::ui::FontPickerCombo& picker) {
  picker.showPopup();
  QApplication::processEvents();
  QWidget* popup = nullptr;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QLatin1String(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      popup = widget;
    }
  }
  CHECK(popup != nullptr);
  auto* list = popup == nullptr ? nullptr : popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(list != nullptr);
  return {popup, list};
}

// The families of the open list's rows in extra section `section` (-1: the rows outside every
// extra section).
QStringList missing_font_picker_section_rows(const QListView& list, int section) {
  QStringList out;
  const auto* model = list.model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row, 0);
    if (index.data(patchy::ui::kFontPickerRowKindRole).toInt() == static_cast<int>(patchy::ui::FontPickerRowKind::family) &&
        index.data(patchy::ui::kFontPickerExtraSectionRole).toInt() == section) {
      out.append(index.data(Qt::DisplayRole).toString());
    }
  }
  return out;
}

// The view that shows `row` of the open list: the pinned pane above the divider for the rows of the
// top sections, else the full list. Row numbers are the same in both.
QListView* missing_font_picker_row_view(QListView& list, int row) {
  auto* pinned = list.window()->findChild<QListView*>(QStringLiteral("textFontPickerRecentList"));
  return pinned != nullptr && pinned->isVisible() && row < pinned->model()->rowCount() ? pinned : &list;
}

int missing_font_picker_row(const QListView& list, const QString& family, int section) {
  const auto* model = list.model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row, 0);
    if (index.data(patchy::ui::kFontPickerRowKindRole).toInt() == static_cast<int>(patchy::ui::FontPickerRowKind::family) &&
        index.data(patchy::ui::kFontPickerExtraSectionRole).toInt() == section &&
        index.data(Qt::DisplayRole).toString() == family) {
      return row;
    }
  }
  return -1;
}

// Hovers `position` in the list's viewport like a real mouse: the hover row shows the row buttons.
void hover_missing_font_picker(QListView& list, const QPoint& position) {
  auto* viewport = list.viewport();
  const QPointF global = viewport->mapToGlobal(QPointF(position));
  QHoverEvent hover(QEvent::HoverMove, QPointF(position), global, QPointF(-1, -1));
  QApplication::sendEvent(viewport, &hover);
  QMouseEvent move(QEvent::MouseMove, QPointF(position), global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(viewport, &move);
  QApplication::processEvents();
}

// GitHub issue 692 follow-up: a font picked by hand is remembered even when it is the font the
// row started on (Wingdings for Wine Wingdings is the built-in recommendation); a row left
// untouched still records nothing.
void ui_missing_fonts_dialog_remembers_a_hand_pick_of_the_suggestion() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);

  MainWindow window;
  show_window(window);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  const auto add_document = [&](const QString& title) {
    auto document = white_document();
    const auto id = document.add_layer(missing_font_text_layer(document, "Headline", kMissing, 20)).id();
    document.add_layer(missing_font_text_layer(document, "Caption", kOtherMissing, 80));
    window.add_document_session(std::move(document), title);
    QApplication::processEvents();
    return id;
  };
  const auto run_dialog = [&](const std::function<void(QDialog&, const MissingFontRow&)>& act) {
    auto seen = std::make_shared<int>(0);
    handle_missing_fonts_dialog(
        [&](QDialog& dialog) {
          const auto row = missing_font_row_widgets(dialog, kMissing);
          CHECK(row.picker != nullptr && row.resolve != nullptr);
          if (row.picker == nullptr || row.resolve == nullptr) {
            dialog.reject();
            return;
          }
          act(dialog, row);
        },
        seen);
    action->trigger();
    process_events_for(200);
    CHECK(*seen == 1);
  };

  // The font the row starts on, picked again from its list; the other row is left alone.
  const auto first_id = add_document(QStringLiteral("Hand Pick"));
  QString recommended;
  bool picked = false;
  bool starts_on_private_face = false;
  run_dialog([&](QDialog& dialog, const MissingFontRow& row) {
    CHECK(row.chosen_before == nullptr);
    recommended = row.picker->currentFont().family();
    // With no stand-in to suggest, the row starts on the face drawing the text now. On macOS
    // that is the private system face (".AppleSystemUIFont"), which the picker leaves out of
    // its list, so there is no row to pick by hand.
    if (QFontDatabase::isPrivateFamily(recommended)) {
      starts_on_private_face = true;
      dialog.reject();
      return;
    }
    const auto [popup, list] = open_missing_font_picker(*row.picker);
    if (popup == nullptr || list == nullptr) {
      dialog.reject();
      return;
    }
    const int target = missing_font_picker_row(*list, recommended, -1);
    CHECK(target >= 0);
    if (target >= 0) {
      // A Recent row of the family is in the pinned pane, any other in the full list.
      auto* view = missing_font_picker_row_view(*list, target);
      const auto index = view->model()->index(target, 0);
      view->scrollTo(index);
      QApplication::processEvents();
      const auto rect = view->visualRect(index);
      const QPointer<QWidget> alive(popup);  // the pick closes the popup, which deletes itself
      QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(rect.left() + 12, rect.center().y()));
      QApplication::processEvents();
      QApplication::processEvents();
      picked = alive == nullptr || !alive->isVisible();
    }
    CHECK(row.picker->currentFont().family() == recommended);
    row.resolve->click();
  });
  std::fprintf(stderr, "  recommended '%s', picked by hand: %d\n", qPrintable(recommended), picked ? 1 : 0);
  if (starts_on_private_face) {
    patchy::test::skip(patchy::test::SkipKind::platform,
                       "the row starts on a private system font face the font picker does not list");
  }
  CHECK(picked);
  CHECK(!recommended.isEmpty() && layer_font(window, first_id) == recommended);
  const auto remembered = patchy::ui::remembered_font_replacements(kMissing);
  CHECK(remembered.size() == 1U);
  if (remembered.size() == 1U) {
    CHECK(remembered.front().family == recommended && remembered.front().count == 1);
  }
  CHECK(patchy::ui::remembered_font_replacements(kOtherMissing).empty());

  // The next document's row says it was chosen before.
  add_document(QStringLiteral("Hand Pick Again"));
  run_dialog([&](QDialog& dialog, const MissingFontRow& row) {
    CHECK(row.chosen_before != nullptr &&
          row.chosen_before->text() == QString(recommended));
    CHECK(row.picker->currentFont().family() == recommended);
    dialog.reject();
  });
}

// GitHub issue 692 follow-up: the x on a "Chosen before" row forgets that one pick for this
// missing font. The list updates in place, the font stays in the rest of the list, and the
// next popup lists only what is left.
void ui_missing_fonts_picker_chosen_before_x_forgets_the_pick() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const ReplacementMemoryReset memory;
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  const auto missing = screenshot_missing_font();
  QStringList candidates;
  for (const auto& substitute : patchy::ui::installed_text_font_substitutes(missing, QStringLiteral("Headline"))) {
    candidates.append(substitute.family);
  }
  QStringList others;
  for (const auto& family : latin_text_families()) {
    if (!candidates.contains(family, Qt::CaseInsensitive)) {
      others.append(family);
    }
  }
  if (others.size() < 2) {
    patchy::test::skip("fewer than two Latin font families beside the suggested ones on this host");
  }
  const auto often = others.at(0);
  const auto once = others.at(1);
  patchy::ui::record_font_replacement(missing, once);
  patchy::ui::record_font_replacement(missing, often);
  patchy::ui::record_font_replacement(missing, often);
  patchy::ui::record_font_replacement(kOtherMissing, once);  // another font's pick stays

  MainWindow window;
  show_window(window);
  auto document = white_document();
  document.add_layer(missing_font_text_layer(document, "Headline", missing, 40));
  window.add_document_session(std::move(document), QStringLiteral("Forget"));
  QApplication::processEvents();
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto row = missing_font_row_widgets(dialog, missing);
        CHECK(row.picker != nullptr);
        if (row.picker == nullptr) {
          dialog.reject();
          return;
        }
        const auto [popup, list] = open_missing_font_picker(*row.picker);
        if (popup == nullptr || list == nullptr) {
          dialog.reject();
          return;
        }
        list->scrollToTop();
        QApplication::processEvents();
        CHECK(missing_font_picker_section_rows(*list, 0) == (QStringList{often, once}));
        // Only the "Chosen before" rows (and Recent's) have the x; the Suggested rows do not.
        const auto* model = list->model();
        for (int r = 0; r < model->rowCount(); ++r) {
          const auto index = model->index(r, 0);
          const int section = index.data(patchy::ui::kFontPickerExtraSectionRole).toInt();
          if (section == 0) {
            CHECK(index.data(patchy::ui::kFontPickerRowRemovableRole).toBool());
          } else if (section > 0) {
            CHECK(!index.data(patchy::ui::kFontPickerRowRemovableRole).toBool());
          }
        }
        const int target = missing_font_picker_row(*list, once, 0);
        CHECK(target >= 0);
        if (target < 0) {
          popup->close();
          dialog.reject();
          return;
        }
        // The "Chosen before" rows sit in the pinned pane above the full list.
        auto* section_view = missing_font_picker_row_view(*list, target);
        CHECK(section_view != list);
        const auto x_rect = patchy::ui::font_picker_row_button_rect(
            section_view->visualRect(section_view->model()->index(target, 0)),
            patchy::ui::FontPickerRowButton::remove_recent, true);
        hover_missing_font_picker(*section_view, x_rect.center());
        save_widget_artifact("issue692_missing_fonts_chosen_before_remove", *popup);
        QTest::mouseClick(section_view->viewport(), Qt::LeftButton, Qt::NoModifier, x_rect.center());
        QApplication::processEvents();  // the action runs queued
        QApplication::processEvents();
        CHECK(popup->isVisible());
        CHECK(row.picker->currentFont().family() == often);  // the x picks nothing
        CHECK(missing_font_picker_section_rows(*list, 0) == QStringList{often});
        CHECK(missing_font_picker_section_rows(*list, -1).contains(once));  // still in the full list
        const auto left = patchy::ui::remembered_font_replacements(missing);
        CHECK(left.size() == 1U && left.front().family == often && left.front().count == 2);
        CHECK(patchy::ui::remembered_font_replacements(kOtherMissing).size() == 1U);
        popup->close();
        QApplication::processEvents();
        // The next popup lists only the pick that is left.
        const auto sections = picker_extra_sections(*row.picker);
        CHECK(!sections.empty());
        if (!sections.empty()) {
          CHECK(sections.front().title == QStringLiteral("Chosen before"));
          CHECK(sections.front().families == QStringList{often});
        }
        dialog.reject();
      },
      seen);
  action->trigger();
  process_events_for(200);
  CHECK(*seen == 1);
}

// GitHub issue 692 follow-up: forgetting one remembered pick removes only that one; a font left
// with no pick leaves the stored list.
void ui_missing_font_replacement_memory_forgets_one_pick() {
  const ReplacementMemoryReset memory;
  using patchy::ui::forget_font_replacement;
  using patchy::ui::record_font_replacement;
  using patchy::ui::remembered_font_replacements;
  const auto font = QStringLiteral("Patchy Forget Font");
  const auto other = QStringLiteral("Patchy Other Forget Font");
  record_font_replacement(font, QStringLiteral("Alpha"));
  record_font_replacement(font, QStringLiteral("Beta"));
  record_font_replacement(font, QStringLiteral("Beta"));
  record_font_replacement(other, QStringLiteral("Beta"));
  forget_font_replacement(QStringLiteral("PatchyForgetFont"), QStringLiteral("beta"));  // same font, case ignored
  auto picks = remembered_font_replacements(font);
  CHECK(picks.size() == 1U);
  if (picks.size() == 1U) {
    CHECK(picks.front().family == QStringLiteral("Alpha") && picks.front().count == 1);
  }
  CHECK(remembered_font_replacements(other).size() == 1U);
  forget_font_replacement(font, QStringLiteral("Gamma"));  // never chosen: nothing changes
  forget_font_replacement(QString(), QStringLiteral("Alpha"));
  forget_font_replacement(font, QString());
  CHECK(remembered_font_replacements(font).size() == 1U);
  forget_font_replacement(font, QStringLiteral("Alpha"));
  CHECK(remembered_font_replacements(font).empty());
  CHECK(remembered_font_replacements(other).size() == 1U);
  forget_font_replacement(other, QStringLiteral("Beta"));
  CHECK(!patchy::ui::app_settings().contains(QString::fromLatin1(patchy::ui::kMissingFontReplacementsKey)));
}

}  // namespace

// GitHub issue 774 follow-up (the reporter's layout): a row's second line on the right sits under
// its checkbox and picker ("Suggested:" under "Replace with:", the font and reason under the
// picker), and a long suggestion wraps in the picker's column instead of widening the dialog, in
// English and in German. Rows are built by hand so the long name is the same on any host.
void ui_missing_fonts_dialog_puts_the_suggestion_under_the_picker() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto families = latin_text_families();
  if (families.empty()) {
    patchy::test::skip("no Latin font family on this host");
  }
  const auto short_name = families.at(0);
  const auto long_name = QStringLiteral("Patchy Suggested Font With A Very Long Family Name Extra Condensed Display");
  using patchy::FontClass;
  using patchy::ui::MissingFontEntry;
  using patchy::ui::MissingFontSuggestion;
  const auto entry = [](const QString& suggested) {
    MissingFontEntry row{QStringLiteral("Patchy Missing Font 774"), false, 3, suggested};
    row.recommended = suggested;
    row.suggestion = MissingFontSuggestion::newer_release;
    row.candidates = {{suggested, MissingFontSuggestion::newer_release, FontClass::unknown}};
    return row;
  };
  struct Measured {
    int dialog_width{0};
    int scroll_minimum{0};
    int text_lines{0};
  };
  MainWindow window;
  show_window(window);
  auto seen = std::make_shared<int>(0);
  const auto measure = [&](const QString& suggested, const QString& reason, const char* artifact) {
    Measured measured;
    const std::vector<MissingFontEntry> fonts{entry(suggested)};
    handle_missing_fonts_dialog(
        [&](QDialog& dialog) {
          auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck0"));
          auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo0"));
          auto* label = dialog.findChild<QLabel*>(QStringLiteral("missingFontNoteLabel0"));
          auto* text = dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion0"));
          auto* detail = dialog.findChild<QLabel*>(QStringLiteral("missingFontDetail"));
          auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("missingFontsScroll"));
          CHECK(check != nullptr && picker != nullptr && label != nullptr && text != nullptr && detail != nullptr &&
                scroll != nullptr);
          if (check == nullptr || picker == nullptr || label == nullptr || text == nullptr || detail == nullptr ||
              scroll == nullptr) {
            dialog.reject();
            return;
          }
          CHECK(label->text() == QObject::tr("Suggested:"));
          CHECK(text->text() == QStringLiteral("%1 (%2)").arg(suggested, reason));
          // The label under the checkbox, the text under the picker and as wide as it, and the
          // "Used in" line on the second line of the name column.
          CHECK(label->geometry().left() == check->geometry().left());
          CHECK(label->geometry().top() > check->geometry().bottom());
          CHECK(text->geometry().left() == picker->geometry().left());
          CHECK(text->width() >= picker->width());
          CHECK(text->geometry().top() > picker->geometry().bottom());
          CHECK(std::abs(text->geometry().top() - label->geometry().top()) <= 1);
          CHECK(std::abs(detail->geometry().top() - label->geometry().top()) <= 1);
          CHECK(detail->geometry().right() < check->geometry().left());
          measured.dialog_width = dialog.width();
          measured.scroll_minimum = scroll->minimumWidth();
          measured.text_lines = std::max(1, text->height() / std::max(1, text->fontMetrics().lineSpacing()));
          save_widget_artifact(artifact, dialog);
          dialog.reject();
        },
        seen);
    static_cast<void>(patchy::ui::run_missing_fonts_dialog(&window, fonts, true));
    process_events_for(100);
    return measured;
  };

  auto& manager = patchy::ui::LocalizationManager::instance();
  for (const auto* language : {"en", "de"}) {
    CHECK(manager.set_language(QString::fromLatin1(language), false));
    QApplication::processEvents();
    const auto reason = QObject::tr("same design, newer release");
    const auto before = *seen;
    const auto short_row = measure(short_name, reason, "ui_missing_fonts_dialog_suggestion_under_picker");
    const auto long_row =
        measure(long_name, reason,
                std::string_view(language) == "de" ? "ui_missing_fonts_dialog_long_suggestion_wraps_de"
                                                   : "ui_missing_fonts_dialog_long_suggestion_wraps");
    CHECK(*seen == before + 2);
    // The long suggestion wraps onto more lines and the window stays as wide.
    CHECK(long_row.text_lines > short_row.text_lines);
    CHECK(long_row.scroll_minimum == short_row.scroll_minimum);
    CHECK(long_row.dialog_width == short_row.dialog_width);
    if (long_row.dialog_width != short_row.dialog_width || long_row.scroll_minimum != short_row.scroll_minimum) {
      std::fprintf(stderr, "  %s: dialog %d -> %d, list minimum %d -> %d\n", language, short_row.dialog_width,
                   long_row.dialog_width, short_row.scroll_minimum, long_row.scroll_minimum);
    }
  }
  CHECK(manager.set_language(QStringLiteral("en"), false));
  QApplication::processEvents();
}

// GitHub issue 774 follow-up 3 (the reporter's numbers, Seth's rule): kMissingFontColumnGap
// between the name column and the "Replace with:" column; a picker of fixed width that holds a
// family name of kMissingFontPickerNameLength capital W and never grows with the window; a longer
// name keeps its whole text in the field's tooltip; the line under the picker uses the spare width.
void ui_missing_fonts_dialog_column_gap_and_picker_width() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto families = latin_text_families();
  if (families.empty()) {
    patchy::test::skip("no Latin font family on this host");
  }
  const auto suggested = families.at(0);
  using patchy::FontClass;
  using patchy::ui::MissingFontEntry;
  using patchy::ui::MissingFontSuggestion;
  MissingFontEntry row{QStringLiteral("Patchy Missing Font 774"), false, 12, suggested};
  row.recommended = suggested;
  row.suggestion = MissingFontSuggestion::newer_release;
  row.candidates = {{suggested, MissingFontSuggestion::newer_release, FontClass::unknown}};
  const std::vector<MissingFontEntry> fonts{row};
  const auto fits = QString(patchy::ui::kMissingFontPickerNameLength, QLatin1Char('W'));
  const auto too_long = QString(patchy::ui::kMissingFontPickerNameLength + 9, QLatin1Char('W'));

  MainWindow window;
  show_window(window);
  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck0"));
        auto* picker = dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo0"));
        auto* detail = dialog.findChild<QLabel*>(QStringLiteral("missingFontDetail"));
        auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingFontName0"));
        auto* text = dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion0"));
        CHECK(check != nullptr && picker != nullptr && detail != nullptr && name != nullptr && text != nullptr);
        if (check == nullptr || picker == nullptr || detail == nullptr || name == nullptr || text == nullptr ||
            picker->lineEdit() == nullptr) {
          dialog.reject();
          return;
        }
        // The gap: the name column's cells end exactly kMissingFontColumnGap before the box.
        const auto name_column_right = std::max(detail->geometry().right(), name->geometry().right());
        if (check->geometry().left() - name_column_right - 1 != patchy::ui::kMissingFontColumnGap) {
          std::fprintf(stderr, "  name %d..%d, detail %d..%d, box from %d, picker %d..%d\n", name->geometry().left(),
                       name->geometry().right(), detail->geometry().left(), detail->geometry().right(),
                       check->geometry().left(), picker->geometry().left(), picker->geometry().right());
        }
        CHECK(check->geometry().left() - name_column_right - 1 == patchy::ui::kMissingFontColumnGap);
        // A fixed width, at least the reporter's 230 px.
        const auto width = picker->width();
        CHECK(picker->minimumWidth() == width && picker->maximumWidth() == width);
        CHECK(width >= patchy::ui::kMissingFontPickerMinimumWidth);
        // The longest name in capital W fits the closed picker's text room, without a tooltip.
        auto* edit = picker->lineEdit();
        QStyleOptionFrame frame;
        frame.initFrom(edit);
        frame.rect = edit->rect();
        frame.lineWidth = 0;
        const auto room = edit->style()->subElementRect(QStyle::SE_LineEditContents, &frame, edit).width() - 4 -
                          edit->textMargins().left() - edit->textMargins().right();
        const QFontMetricsF metrics(edit->font());
        CHECK(metrics.horizontalAdvance(fits) <= room);
        if (metrics.horizontalAdvance(fits) > room) {
          std::fprintf(stderr, "  %d W: %.1f px in a %d px field\n", patchy::ui::kMissingFontPickerNameLength,
                       metrics.horizontalAdvance(fits), room);
        }
        {
          const QSignalBlocker blocker(picker);
          edit->setText(fits);
        }
        CHECK(edit->toolTip().isEmpty());
        save_widget_artifact("ui_missing_fonts_dialog_longest_w_name_fits", dialog);
        // A longer one shows from its start, with its whole name in the tooltip.
        {
          const QSignalBlocker blocker(picker);
          edit->setText(too_long);
        }
        CHECK(edit->toolTip() == too_long);
        {
          const QSignalBlocker blocker(picker);
          edit->setText(suggested);
        }
        CHECK(edit->toolTip().isEmpty());
        // A wider window: the picker keeps its width and stays beside the box; the line under it
        // gets the spare width.
        const auto text_width = text->width();
        const auto picker_left = picker->geometry().left();
        dialog.resize(dialog.width() + 200, dialog.height());
        process_events_for(50);
        CHECK(picker->width() == width);
        CHECK(picker->geometry().left() == picker_left);
        CHECK(text->width() >= text_width + 150);
        CHECK(check->geometry().left() - std::max(detail->geometry().right(), name->geometry().right()) - 1 ==
              patchy::ui::kMissingFontColumnGap);
        dialog.reject();
      },
      seen);
  static_cast<void>(patchy::ui::run_missing_fonts_dialog(&window, fonts, true));
  process_events_for(100);
  CHECK(*seen == 1);
}

std::vector<patchy::test::TestCase> missing_fonts_tests() {
  return {
      {"ui_missing_font_psd_keeps_its_font_name_until_resolved", ui_missing_font_psd_keeps_its_font_name_until_resolved},
      {"ui_missing_font_render_uses_the_table_substitute_and_keeps_the_name",
       ui_missing_font_render_uses_the_table_substitute_and_keeps_the_name},
      {"ui_missing_fonts_dialog_offers_the_installed_substitute_first",
       ui_missing_fonts_dialog_offers_the_installed_substitute_first},
      {"ui_missing_font_edit_prompt_picks_the_font", ui_missing_font_edit_prompt_picks_the_font},
      {"ui_missing_font_replacement_keeps_the_last_line_of_a_tight_box",
       ui_missing_font_replacement_keeps_the_last_line_of_a_tight_box},
      {"ui_missing_font_edits_of_several_layers_ask_once", ui_missing_font_edits_of_several_layers_ask_once},
      {"ui_missing_font_layer_takes_the_font_picked_in_the_options_bar",
       ui_missing_font_layer_takes_the_font_picked_in_the_options_bar},
      {"ui_script_edits_text_in_a_missing_font_unasked", ui_script_edits_text_in_a_missing_font_unasked},
      {"ui_missing_font_edit_session_uses_the_table_substitute", ui_missing_font_edit_session_uses_the_table_substitute},
      {"ui_new_text_uses_the_options_bar_font_after_a_missing_font_layer",
       ui_new_text_uses_the_options_bar_font_after_a_missing_font_layer},
      {"ui_options_bar_names_a_missing_font_family", ui_options_bar_names_a_missing_font_family},
      {"ui_options_bar_splits_a_missing_font_into_family_and_style",
       ui_options_bar_splits_a_missing_font_into_family_and_style},
      {"ui_first_text_layer_in_a_generic_app_font_has_no_missing_font_badge",
       ui_first_text_layer_in_a_generic_app_font_has_no_missing_font_badge},
      {"ui_hidden_missing_font_text_layer_still_warns_before_substitution",
       ui_hidden_missing_font_text_layer_still_warns_before_substitution},
      {"ui_missing_font_badge_clears_when_the_substitution_is_accepted",
       ui_missing_font_badge_clears_when_the_substitution_is_accepted},
      {"ui_resolve_missing_fonts_replaces_the_font_in_every_layer",
       ui_resolve_missing_fonts_replaces_the_font_in_every_layer},
      {"ui_resolve_missing_fonts_keeps_the_type_tools_font_and_size",
       ui_resolve_missing_fonts_keeps_the_type_tools_font_and_size},
      {"ui_resolve_missing_fonts_shows_the_selected_text_layer", ui_resolve_missing_fonts_shows_the_selected_text_layer},
      {"ui_text_layer_passes_keep_the_type_options_without_a_text_layer",
       ui_text_layer_passes_keep_the_type_options_without_a_text_layer},
      {"ui_update_all_text_layers_rerenders_installed_font_layers",
       ui_update_all_text_layers_rerenders_installed_font_layers},
      {"ui_update_all_text_layers_rewrites_photoshop_text", ui_update_all_text_layers_rewrites_photoshop_text},
      {"ui_update_all_text_layers_keeps_the_line_composer", ui_update_all_text_layers_keeps_the_line_composer},
      {"ui_update_all_text_layers_keeps_the_line_composer_if_available",
       ui_update_all_text_layers_keeps_the_line_composer_if_available},
      {"ui_update_all_text_layers_keeps_photoshop_anchor_kerning_and_anti_aliasing",
       ui_update_all_text_layers_keeps_photoshop_anchor_kerning_and_anti_aliasing},
      {"ui_update_all_text_layers_refreshes_the_layers_panel_once",
       ui_update_all_text_layers_refreshes_the_layers_panel_once},
      {"ui_script_rerender_text_rebuilds_the_layers_panel_a_fixed_number_of_times_per_call",
       ui_script_rerender_text_rebuilds_the_layers_panel_a_fixed_number_of_times_per_call},
      {"ui_update_all_text_layers_puts_photoshop_baselines_on_the_anchor",
       ui_update_all_text_layers_puts_photoshop_baselines_on_the_anchor},
      {"ui_replace_all_missing_fonts_uses_recommendations_then_the_default",
       ui_replace_all_missing_fonts_uses_recommendations_then_the_default},
      {"ui_missing_fonts_dialog_shows_family_and_style_apart", ui_missing_fonts_dialog_shows_family_and_style_apart},
      {"ui_missing_fonts_dialog_lists_fonts_by_name", ui_missing_fonts_dialog_lists_fonts_by_name},
      {"ui_missing_fonts_dialog_remembers_the_replacement_chosen",
       ui_missing_fonts_dialog_remembers_the_replacement_chosen},
      {"ui_missing_fonts_dialog_skips_a_remembered_font_that_is_not_installed",
       ui_missing_fonts_dialog_skips_a_remembered_font_that_is_not_installed},
      {"ui_missing_fonts_picker_orders_chosen_before_by_count", ui_missing_fonts_picker_orders_chosen_before_by_count},
      {"ui_missing_fonts_picker_suggests_every_candidate_with_its_reason",
       ui_missing_fonts_picker_suggests_every_candidate_with_its_reason},
      {"ui_missing_fonts_dialog_puts_the_suggestion_under_the_picker",
       ui_missing_fonts_dialog_puts_the_suggestion_under_the_picker},
      {"ui_missing_fonts_dialog_column_gap_and_picker_width", ui_missing_fonts_dialog_column_gap_and_picker_width},
      {"ui_replace_all_missing_fonts_uses_the_remembered_replacement",
       ui_replace_all_missing_fonts_uses_the_remembered_replacement},
      {"ui_missing_fonts_untouched_suggestion_and_cancel_remember_nothing",
       ui_missing_fonts_untouched_suggestion_and_cancel_remember_nothing},
      {"ui_missing_font_replacement_memory_counts_orders_and_caps",
       ui_missing_font_replacement_memory_counts_orders_and_caps},
      {"ui_missing_fonts_dialog_remembers_a_hand_pick_of_the_suggestion",
       ui_missing_fonts_dialog_remembers_a_hand_pick_of_the_suggestion},
      {"ui_missing_fonts_picker_chosen_before_x_forgets_the_pick", ui_missing_fonts_picker_chosen_before_x_forgets_the_pick},
      {"ui_missing_font_replacement_memory_forgets_one_pick", ui_missing_font_replacement_memory_forgets_one_pick},
      {"ui_missing_fonts_dialog_shows_on_open_until_turned_off", ui_missing_fonts_dialog_shows_on_open_until_turned_off},
      {"ui_missing_fonts_cancel_keeps_fonts_and_saves_dont_show", ui_missing_fonts_cancel_keeps_fonts_and_saves_dont_show},
      {"ui_unattended_open_skips_the_missing_fonts_dialog", ui_unattended_open_skips_the_missing_fonts_dialog},
      {"ui_transforming_missing_font_text_warns_and_keeps_its_pixels",
       ui_transforming_missing_font_text_warns_and_keeps_its_pixels},
      {"ui_font_caches_stay_consistent_across_threads_while_the_database_changes",
       ui_font_caches_stay_consistent_across_threads_while_the_database_changes},
  };
}

namespace {

// GitHub issue 463 follow-up 2: a document saved with Wine's Wingdings names "WineWingdings"
// ("Wine Wingdings" once humanized). With the Windows Wingdings installed, Resolve Missing Fonts
// picks it as a same-widths match; a symbol font with no installed copy is never offered a text
// font: its row starts unticked, says why, and Resolve Fonts leaves it alone.
void ui_missing_fonts_dialog_offers_symbol_fonts_only_a_copy() {
  register_same_type_test_fonts();
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Wingdings);
  const auto wine = QStringLiteral("Wine Wingdings");
  const auto dingbats = QStringLiteral("Patchy Missing Dingbats");
  const auto demanded = QStringLiteral("J");
  CHECK(!patchy::ui::available_text_family_match(wine).has_value());
  CHECK(patchy::ui::text_font_class(wine) == patchy::FontClass::symbol);
  CHECK(patchy::ui::text_font_class(dingbats) == patchy::FontClass::symbol);
  CHECK(patchy::ui::installed_text_font_substitutes(dingbats, demanded).empty());
  const auto wine_substitutes = patchy::ui::installed_text_font_substitutes(wine, demanded);
  const bool have_wingdings = !wine_substitutes.empty();
  if (have_wingdings) {
    CHECK(wine_substitutes.size() == 1U);
    CHECK(wine_substitutes.front().family == QStringLiteral("Wingdings") &&
          wine_substitutes.front().match == patchy::FontSubstituteMatch::metric);
  }
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  auto document = white_document();
  const auto wine_id = document.add_layer(missing_font_text_layer(document, "J", wine, 20)).id();
  const auto dingbats_id = document.add_layer(missing_font_text_layer(document, "JKL", dingbats, 70)).id();

  MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Symbol Fonts"));
  QApplication::processEvents();

  auto seen = std::make_shared<int>(0);
  handle_missing_fonts_dialog(
      [&](QDialog& dialog) {
        const auto row_widgets = [&dialog](int row) {
          return std::tuple{
              dialog.findChild<QCheckBox*>(QStringLiteral("missingFontReplaceCheck%1").arg(row)),
              dialog.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("missingFontReplacementCombo%1").arg(row)),
              dialog.findChild<QLabel*>(QStringLiteral("missingFontSuggestion%1").arg(row)),
              dialog.findChild<QLabel*>(QStringLiteral("missingFontNoSymbolMatch%1").arg(row))};
        };
        const auto expect_unresolved = [&row_widgets](int row) {
          const auto [check, picker, suggestion, note] = row_widgets(row);
          CHECK(check != nullptr && !check->isChecked());
          CHECK(picker != nullptr && !picker->isEnabled());
          CHECK(suggestion == nullptr);
          CHECK(note != nullptr && note->text() == QStringLiteral("No installed font has the same symbols"));
        };
        const auto wine_row = missing_font_row(dialog, wine);
        const auto dingbats_row = missing_font_row(dialog, dingbats);
        CHECK(wine_row >= 0 && dingbats_row >= 0);
        expect_unresolved(dingbats_row);
        auto* resolve = dialog.findChild<QPushButton*>(QStringLiteral("missingFontsResolveButton"));
        CHECK(resolve != nullptr);
        if (have_wingdings) {
          const auto [check, picker, suggestion, note] = row_widgets(wine_row);
          CHECK(check != nullptr && check->isChecked());
          CHECK(picker != nullptr && picker->isEnabled() && picker->currentFont().family() == QStringLiteral("Wingdings"));
          CHECK(suggestion != nullptr &&
                suggestion->text() == QStringLiteral("Wingdings (same character widths)"));
          CHECK(note == nullptr);
          CHECK(resolve != nullptr && resolve->isEnabled());
          save_widget_artifact("ui_missing_fonts_dialog_symbol_fonts", dialog);
          if (resolve != nullptr) {
            resolve->click();
          }
        } else {
          expect_unresolved(wine_row);
          CHECK(resolve != nullptr && !resolve->isEnabled());
          save_widget_artifact("ui_missing_fonts_dialog_symbol_fonts", dialog);
          dialog.reject();
        }
      },
      seen);
  auto* action = window.findChild<QAction*>(QStringLiteral("typeResolveMissingFontsAction"));
  CHECK(action != nullptr);
  if (action == nullptr) {
    return;
  }
  action->trigger();
  process_events_for(300);
  CHECK(*seen == 1);
  CHECK(layer_font(window, wine_id) == (have_wingdings ? QStringLiteral("Wingdings") : wine));
  CHECK(layer_font(window, dingbats_id) == dingbats);
}

}  // namespace

std::vector<patchy::test::TestCase> missing_font_type_tests() {
  return {
      {"ui_missing_fonts_dialog_offers_symbol_fonts_only_a_copy", ui_missing_fonts_dialog_offers_symbol_fonts_only_a_copy},
      {"ui_missing_fonts_dialog_offers_a_same_type_default_for_unlisted_fonts",
       ui_missing_fonts_dialog_offers_a_same_type_default_for_unlisted_fonts},
      {"ui_missing_font_same_type_default_reaches_edit_and_render",
       ui_missing_font_same_type_default_reaches_edit_and_render},
      {"ui_missing_font_type_psds_suggest_a_same_type_font", ui_missing_font_type_psds_suggest_a_same_type_font},
      {"ui_fontconfig_font_types_follow_the_system_rules", ui_fontconfig_font_types_follow_the_system_rules},
  };
}
