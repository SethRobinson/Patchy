// New Document options (docs/new-document.md): the Color Mode list and Color Profile line
// (GitHub issue 360), the empty-layer preference (issue 363), the Name field and saved
// presets (issue 374), and the templates' own units (local-013), plus app.newDocument's
// matching options.
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/measurement_units.hpp"
#include "ui/modifier_names.hpp"
#include "ui/new_document_dialog.hpp"
#include "ui/script_engine.hpp"
#include "ui/theme_palette.hpp"
#include "ui/ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"

#include <QAction>
#include <QApplication>
#include <QApplicationStateChangeEvent>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSet>
#include <QStandardItemModel>
#include <QStyleHints>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;
using patchy::test::ui::scripting_support::wait_for_run_end;

// Starts each test from no remembered New Document state (the Recent row, presets, the
// last group, the preference) and puts back whatever the store held afterwards.
class NewDocumentSettingsScope {
 public:
  NewDocumentSettingsScope() {
    patchy::ui::app_settings().remove(QStringLiteral("newDocument"));
    patchy::ui::app_settings().remove(QStringLiteral("color/cmykProfile"));
    QApplication::clipboard()->clear();
  }

 private:
  SettingsValueRestorer recent_{QStringLiteral("newDocument/recent")};
  SettingsValueRestorer presets_{QStringLiteral("newDocument/userPresets")};
  SettingsValueRestorer category_{QStringLiteral("newDocument/lastCategory")};
  SettingsValueRestorer layer_{QStringLiteral("newDocument/addEmptyLayer")};
  SettingsValueRestorer cmyk_profile_{QStringLiteral("color/cmykProfile")};
};

// Runs `inspect` on the New Document dialog once File > New opens it; `inspect` accepts or
// rejects it.
bool with_new_document_dialog(patchy::ui::MainWindow& window, const std::function<void(QDialog&)>& inspect) {
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyNewDocumentDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    saw_dialog = true;
    inspect(*dialog);
  }));
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  return saw_dialog;
}

void set_pixel_size(QDialog& dialog, int width_value, int height_value) {
  auto* unit = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentUnitCombo"));
  auto* width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentWidthSpin"));
  auto* height = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentHeightSpin"));
  CHECK(unit != nullptr && width != nullptr && height != nullptr);
  if (unit == nullptr || width == nullptr || height == nullptr) {
    return;
  }
  unit->setCurrentIndex(unit->findData(static_cast<int>(patchy::ui::MeasurementUnit::Pixels)));
  width->setValue(width_value);
  height->setValue(height_value);
  QApplication::processEvents();
}

QListWidgetItem* card_with_id(QListWidget& list, const QString& id) {
  for (int row = 0; row < list.count(); ++row) {
    if (list.item(row)->data(patchy::ui::kNewDocumentPresetIdRole).toString() == id) {
      return list.item(row);
    }
  }
  return nullptr;
}

QString card_size_text(const QListWidgetItem* item) {
  return item != nullptr ? item->data(patchy::ui::kNewDocumentPresetSizeTextRole).toString() : QString();
}

// Paper and print templates show their size in the unit they are specified in (local-013):
// the cards read "210 x 297 mm" or "8.5 x 11 in", picking one switches the Width/Height unit
// to it (a screen template back to Pixels), the document keeps the template's pixels, and
// search finds the shown size. Recent cards and saved presets show their stored unit.
void ui_new_document_templates_show_their_unit() {
  const NewDocumentSettingsScope scope;
  SettingsValueRestorer ruler_units(QStringLiteral("view/rulerUnits"));
  patchy::ui::app_settings().setValue(QStringLiteral("view/rulerUnits"), QStringLiteral("cm"));
  patchy::ui::MainWindow window;
  show_window(window);

  const auto pick = [](QDialog& dialog, const char* chip, const QString& id) {
    if (auto* group = dialog.findChild<QToolButton*>(QLatin1String(chip)); group != nullptr) {
      group->click();
      QApplication::processEvents();
    }
    auto* presets = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentPresetList"));
    auto* card = presets != nullptr ? card_with_id(*presets, id) : nullptr;
    CHECK(card != nullptr);
    if (card != nullptr) {
      presets->setCurrentItem(card);
      QApplication::processEvents();
    }
    return card;
  };

  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* presets = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentPresetList"));
    auto* unit = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentUnitCombo"));
    auto* width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentWidthSpin"));
    auto* height = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentHeightSpin"));
    auto* resolution = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentResolutionSpin"));
    auto* summary = dialog.findChild<QLabel*>(QStringLiteral("newDocumentSummaryLabel"));
    auto* search = dialog.findChild<QLineEdit*>(QStringLiteral("newDocumentSearchEdit"));
    CHECK(presets != nullptr && unit != nullptr && width != nullptr && height != nullptr && resolution != nullptr &&
          summary != nullptr && search != nullptr);
    if (presets == nullptr || unit == nullptr || width == nullptr || height == nullptr || resolution == nullptr ||
        summary == nullptr || search == nullptr) {
      dialog.reject();
      return;
    }
    // The opening card (Default) keeps the remembered unit, here the ruler unit.
    CHECK(unit->currentText() == QStringLiteral("Centimeters"));
    CHECK(card_size_text(card_with_id(*presets, QStringLiteral("screen-1024x768"))) ==
          QStringLiteral("1024 x 768 px"));

    // Every paper and print card reads its nominal size in its own unit.
    const std::vector<std::pair<const char*, const char*>> print_cards = {
        {"print-a6", "105 x 148 mm"},
        {"print-a5", "148 x 210 mm"},
        {"print-a4", "210 x 297 mm"},
        {"print-a3", "297 x 420 mm"},
        {"print-a3-plus", "329 x 483 mm"},
        {"print-a2", "420 x 594 mm"},
        {"print-us-letter", "8.5 x 11 in"},
        {"print-us-legal", "8.5 x 14 in"},
        {"print-tabloid", "11 x 17 in"},
        {"print-business-card-us", "3.5 x 2 in"},
        {"print-business-card-eu", "85 x 55 mm"},
        {"print-poster-18x24", "18 x 24 in"},
    };
    const std::vector<std::pair<const char*, const char*>> photo_cards = {
        {"photo-print-4x6", "4 x 6 in"},       {"print-5x7", "5 x 7 in"},
        {"print-8x10", "8 x 10 in"},           {"photo-print-11x14", "11 x 14 in"},
        {"photo-print-8x8", "8 x 8 in"},       {"photo-print-10x15cm", "10 x 15 cm"},
        {"photo-print-13x18cm", "13 x 18 cm"}, {"photo-3x2-3000", "3000 x 2000 px"},
    };
    for (const auto& [chip, cards] : {std::pair{"newDocumentPrintChip", &print_cards},
                                      std::pair{"newDocumentPhotoChip", &photo_cards}}) {
      if (auto* group = dialog.findChild<QToolButton*>(QLatin1String(chip)); group != nullptr) {
        group->click();
        QApplication::processEvents();
      }
      for (const auto& [id, text] : *cards) {
        const auto shown = card_size_text(card_with_id(*presets, QLatin1String(id)));
        if (shown != QLatin1String(text)) {
          std::cerr << id << " shows " << shown.toStdString() << '\n';
        }
        CHECK(shown == QLatin1String(text));
      }
    }

    // Picking a template takes its unit; the pixels and the resolution stay the template's.
    pick(dialog, "newDocumentPrintChip", QStringLiteral("print-a4"));
    CHECK(unit->currentText() == QStringLiteral("Millimeters"));
    CHECK(std::abs(width->value() - 210.0) < 1e-6);
    CHECK(std::abs(height->value() - 297.0) < 1e-6);
    CHECK(std::abs(resolution->value() - 300.0) < 1e-6);
    CHECK(summary->text().contains(QStringLiteral("2480 x 3508 px")));
    CHECK(summary->text().contains(QStringLiteral("210 x 297 mm at 300 ppi")));
    save_widget_artifact("local_013_new_document_print_a4", dialog);
    // A3+ (Super A3): 329 x 483 mm is 3886 x 5705 px at 300 PPI.
    pick(dialog, "newDocumentPrintChip", QStringLiteral("print-a3-plus"));
    CHECK(unit->currentText() == QStringLiteral("Millimeters"));
    CHECK(std::abs(width->value() - 329.0) < 1e-6);
    CHECK(std::abs(height->value() - 483.0) < 1e-6);
    CHECK(summary->text().contains(QStringLiteral("3886 x 5705 px")));
    CHECK(summary->text().contains(QStringLiteral("329 x 483 mm at 300 ppi")));
    save_widget_artifact("local_013_new_document_print_a3_plus", dialog);
    pick(dialog, "newDocumentPrintChip", QStringLiteral("print-us-letter"));
    CHECK(unit->currentText() == QStringLiteral("Inches"));
    CHECK(std::abs(width->value() - 8.5) < 1e-6);
    CHECK(std::abs(height->value() - 11.0) < 1e-6);
    pick(dialog, "newDocumentPhotoChip", QStringLiteral("photo-print-10x15cm"));
    CHECK(unit->currentText() == QStringLiteral("Centimeters"));
    CHECK(std::abs(width->value() - 10.0) < 1e-6);
    CHECK(std::abs(height->value() - 15.0) < 1e-6);
    pick(dialog, "newDocumentScreenChip", QStringLiteral("screen-1080p"));
    CHECK(unit->currentText() == QStringLiteral("Pixels"));
    CHECK(width->value() == 1920);
    CHECK(summary->text().contains(QStringLiteral("26.667 x 15 in at 72 ppi")));

    // Search matches the shown size as well as the pixels.
    const auto search_ids = [&](const QString& text) {
      search->setText(text);
      QApplication::processEvents();
      QStringList ids;
      for (int row = 0; row < presets->count(); ++row) {
        ids << presets->item(row)->data(patchy::ui::kNewDocumentPresetIdRole).toString();
      }
      return ids;
    };
    auto ids = search_ids(QStringLiteral("210"));
    CHECK(ids.contains(QStringLiteral("print-a4")) && ids.contains(QStringLiteral("print-a5")));
    CHECK(!ids.contains(QStringLiteral("print-us-letter")));
    ids = search_ids(QStringLiteral("8.5"));
    CHECK(ids.contains(QStringLiteral("print-us-letter")) && ids.contains(QStringLiteral("print-us-legal")));
    CHECK(!ids.contains(QStringLiteral("print-a4")));
    ids = search_ids(QStringLiteral("2480"));
    CHECK(ids.contains(QStringLiteral("print-a4")));
    search->clear();
    QApplication::processEvents();

    pick(dialog, "newDocumentPrintChip", QStringLiteral("print-a4"));
    dialog.accept();
  }));
  const auto& document = MainWindowTestAccess::document(window);
  CHECK(document.width() == 2480 && document.height() == 3508);
  CHECK(std::abs(document.print_settings().horizontal_ppi - 300.0) < 1e-6);

  // The Recent card shows its stored unit, and so does a saved preset.
  patchy::ui::app_settings().setValue(
      QStringLiteral("newDocument/userPresets"),
      QStringLiteral(R"([{"id":"user-1","name":"Inch card","w":600,"h":300,"ppi":300,"unit":"in",)"
                     R"("resolutionUnit":0,"background":"#ffffffff","bits":8,"artboards":false}])"));
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* recent = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentRecentList"));
    auto* presets = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentPresetList"));
    auto* unit = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentUnitCombo"));
    auto* width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentWidthSpin"));
    CHECK(recent != nullptr && presets != nullptr && unit != nullptr && width != nullptr);
    if (recent == nullptr || presets == nullptr || unit == nullptr || width == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(card_size_text(card_with_id(*recent, QStringLiteral("last-used"))) == QStringLiteral("210 x 297 mm"));
    CHECK(unit->currentText() == QStringLiteral("Millimeters"));
    CHECK(std::abs(width->value() - 210.0) < 1e-6);
    auto* saved = pick(dialog, "newDocumentSavedChip", QStringLiteral("user-1"));
    CHECK(card_size_text(saved) == QStringLiteral("2 x 1 in"));
    CHECK(unit->currentText() == QStringLiteral("Inches"));
    CHECK(std::abs(width->value() - 2.0) < 1e-6);
    dialog.reject();
  }));

  // A3+ creates its pixels, and the artboard sizes list it after A3 in the Print group.
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    CHECK(pick(dialog, "newDocumentPrintChip", QStringLiteral("print-a3-plus")) != nullptr);
    dialog.accept();
  }));
  CHECK(MainWindowTestAccess::document(window).width() == 3886 &&
        MainWindowTestAccess::document(window).height() == 5705);
  const auto artboard_sizes = patchy::ui::artboard_size_presets();
  const auto a3 = std::find_if(artboard_sizes.begin(), artboard_sizes.end(),
                               [](const auto& preset) { return preset.id == QStringLiteral("print-a3"); });
  CHECK(a3 != artboard_sizes.end() && std::next(a3) != artboard_sizes.end());
  if (a3 != artboard_sizes.end() && std::next(a3) != artboard_sizes.end()) {
    const auto& plus = *std::next(a3);
    CHECK(plus.id == QStringLiteral("print-a3-plus") && plus.name == QStringLiteral("A3+") &&
          plus.size == QSize(3886, 5705) && plus.group == QStringLiteral("Print"));
  }
}

// GitHub issue 360: Color Mode holds RGB Color and CMYK Proof; CMYK Proof creates the
// document in CMYK Proof and the Color Profile line names the Preferences CMYK profile; the
// Last Used card brings the mode back; under the formula the CMYK Proof entry is greyed.
void ui_new_document_color_mode_creates_cmyk_proof() {
  NewDocumentSettingsScope scope;
  patchy::ui::MainWindow window;
  show_window(window);
  const auto srgb_name = QStringLiteral("sRGB IEC61966-2.1");

  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentColorModeCombo"));
    auto* profile = dialog.findChild<QLabel*>(QStringLiteral("newDocumentColorProfileLabel"));
    CHECK(mode != nullptr && profile != nullptr);
    if (mode == nullptr || profile == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(mode->count() == 2);
    CHECK(mode->itemData(0).toString() == QStringLiteral("rgb"));
    CHECK(mode->itemData(1).toString() == QStringLiteral("cmykProof"));
    CHECK(mode->currentIndex() == 0);
    CHECK(profile->text() == srgb_name);
    save_widget_artifact("issue_360_new_document_rgb", dialog);
    mode->setCurrentIndex(1);
    QApplication::processEvents();
    CHECK(profile->text().endsWith(QStringLiteral(", from Preferences")));
    CHECK(!profile->text().contains(srgb_name));
    save_widget_artifact("issue_360_new_document_cmyk_proof", dialog);
    set_pixel_size(dialog, 120, 80);
    dialog.accept();
  }));
  const auto proof_index = MainWindowTestAccess::session_count(window) - 1;
  CHECK(MainWindowTestAccess::session_cmyk_proof(window, proof_index));
  CHECK(require_action(window, "imageModeCmykProofAction")->isChecked());

  // Last Used restores CMYK Proof; RGB Color creates a plain RGB document.
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentColorModeCombo"));
    CHECK(mode != nullptr && mode->currentIndex() == 1);
    if (mode != nullptr) {
      mode->setCurrentIndex(0);
    }
    dialog.accept();
  }));
  const auto rgb_index = MainWindowTestAccess::session_count(window) - 1;
  CHECK(!MainWindowTestAccess::session_cmyk_proof(window, rgb_index));
  CHECK(require_action(window, "imageModeRgbAction")->isChecked());
}

void ui_new_document_color_mode_needs_a_cmyk_profile() {
  NewDocumentSettingsScope scope;
  patchy::ui::app_settings().setValue(QStringLiteral("color/cmykProfile"), QStringLiteral("formula"));
  {
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
      auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentColorModeCombo"));
      CHECK(mode != nullptr);
      if (mode != nullptr) {
        auto* model = qobject_cast<QStandardItemModel*>(mode->model());
        CHECK(model != nullptr && model->item(0)->isEnabled() && !model->item(1)->isEnabled());
      }
      dialog.reject();
    }));
  }
  // The next window installs the default (Automatic) space again.
  patchy::ui::app_settings().remove(QStringLiteral("color/cmykProfile"));
  patchy::ui::MainWindow restored;
  show_window(restored);
}

// GitHub issue 363: the preference is on by default (Background plus an empty Paint Layer);
// off, File > New creates the Background alone, selected.
void ui_new_document_empty_layer_preference() {
  NewDocumentSettingsScope scope;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  bool saw_preferences = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* check = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesNewDocumentEmptyLayerCheck"));
    CHECK(check != nullptr);
    if (check != nullptr) {
      CHECK(check->isChecked());
      check->setChecked(false);
      if (auto* group = check->parentWidget(); group != nullptr) {
        save_widget_artifact("issue_363_preferences_empty_layer", *group);
      }
    }
    saw_preferences = true;
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_preferences);
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("newDocument/addEmptyLayer"), true).toBool());

  accept_new_document_dialog(200, 100);
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  const auto& alone = std::as_const(MainWindowTestAccess::document(window));
  CHECK(alone.layers().size() == 1);
  CHECK(alone.layers().size() == 1 && alone.layers().front().name() == "Background");
  CHECK(alone.active_layer_id() == alone.layers().front().id());
  CHECK(layer_list != nullptr && layer_list->count() == 1);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Background"))->isSelected());

  patchy::ui::app_settings().setValue(QStringLiteral("newDocument/addEmptyLayer"), true);
  accept_new_document_dialog(200, 100);
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  CHECK(std::as_const(MainWindowTestAccess::document(window)).layers().size() == 2);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Paint Layer"))->isSelected());
}

// GitHub issue 363, follow-up: the dialog's Empty Layer checkbox opens at the preference (on
// and off), decides for that one document, and never writes the preference. Artboards grey it.
void ui_new_document_empty_layer_checkbox() {
  NewDocumentSettingsScope scope;
  const auto key = QStringLiteral("newDocument/addEmptyLayer");
  patchy::ui::MainWindow window;
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }

  // Preference on (the default): the box starts checked; unchecked, Create gives the
  // Background alone, selected.
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* empty_layer = dialog.findChild<QCheckBox*>(QStringLiteral("newDocumentEmptyLayerCheck"));
    auto* artboards = dialog.findChild<QCheckBox*>(QStringLiteral("newDocumentArtboardsCheck"));
    CHECK(empty_layer != nullptr && artboards != nullptr);
    if (empty_layer == nullptr || artboards == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(empty_layer->isChecked());
    CHECK(empty_layer->isEnabled());
    artboards->setChecked(true);
    QApplication::processEvents();
    CHECK(!empty_layer->isEnabled());
    artboards->setChecked(false);
    QApplication::processEvents();
    CHECK(empty_layer->isEnabled());
    empty_layer->setChecked(false);
    save_widget_artifact("issue_363_new_document_empty_layer", dialog);
    set_pixel_size(dialog, 160, 120);
    dialog.accept();
  }));
  {
    const auto& document = std::as_const(MainWindowTestAccess::document(window));
    CHECK(document.layers().size() == 1);
    CHECK(document.layers().size() == 1 && document.layers().front().name() == "Background");
    CHECK(document.active_layer_id() == document.layers().front().id());
    CHECK(layer_list->count() == 1);
    CHECK(require_layer_item(*layer_list, QStringLiteral("Background"))->isSelected());
  }
  CHECK(!patchy::ui::app_settings().contains(key));

  // The next dialog starts from the preference again, not from the last choice.
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* empty_layer = dialog.findChild<QCheckBox*>(QStringLiteral("newDocumentEmptyLayerCheck"));
    CHECK(empty_layer != nullptr && empty_layer->isChecked());
    dialog.reject();
  }));

  // Preference off: the box starts unchecked; checked, Create adds the empty layer.
  patchy::ui::app_settings().setValue(key, false);
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* empty_layer = dialog.findChild<QCheckBox*>(QStringLiteral("newDocumentEmptyLayerCheck"));
    CHECK(empty_layer != nullptr && !empty_layer->isChecked());
    if (empty_layer != nullptr) {
      empty_layer->setChecked(true);
    }
    set_pixel_size(dialog, 160, 120);
    dialog.accept();
  }));
  CHECK(std::as_const(MainWindowTestAccess::document(window)).layers().size() == 2);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Paint Layer"))->isSelected());
  CHECK(!patchy::ui::app_settings().value(key, true).toBool());
}

// GitHub issue 374: the Name field starts as Untitled-N, drops characters a file name cannot
// hold as they are typed, keeps Unicode, and becomes the tab title and the Save As name.
void ui_new_document_name_reaches_tab_and_save_as() {
  NewDocumentSettingsScope scope;
  CHECK(patchy::ui::sanitized_new_document_name(QStringLiteral("  Logo: v1/2*?.. ")) == QStringLiteral("Logo v12"));
  CHECK(patchy::ui::sanitized_new_document_name(QStringLiteral("<>|")).isEmpty());
  const auto unicode_name = QString::fromUtf8(patchy::test::utf8_string(patchy::test::kUnicodeCombinedStem).c_str());
  CHECK(patchy::ui::sanitized_new_document_name(unicode_name) == unicode_name);

  patchy::ui::MainWindow window;
  show_window(window);
  const auto expected_default = QStringLiteral("Untitled-%1").arg(MainWindowTestAccess::session_count(window) + 1);
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* name = dialog.findChild<QLineEdit*>(QStringLiteral("newDocumentNameEdit"));
    CHECK(name != nullptr);
    if (name == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(name->text() == expected_default);
    name->clear();
    QTest::keyClicks(name, QStringLiteral("a?b:c"));
    CHECK(name->text() == QStringLiteral("abc"));
    name->setText(QStringLiteral("Poster: ") + unicode_name + QStringLiteral("."));
    save_widget_artifact("issue_374_new_document_name", dialog);
    set_pixel_size(dialog, 90, 60);
    dialog.accept();
  }));
  const auto expected_name = QStringLiteral("Poster ") + unicode_name;
  CHECK(MainWindowTestAccess::active_session_title(window) == expected_name);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr && tabs->tabText(tabs->currentIndex()).contains(expected_name));

  bool saw_save_as = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    const auto selected = dialog->selectedFiles();
    CHECK(!selected.isEmpty() && QFileInfo(selected.first()).fileName() == expected_name + QStringLiteral(".psd"));
    saw_save_as = true;
    dialog->reject();
  }));
  require_action(window, "fileSaveAsAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_save_as);

  // An empty name falls back to the default.
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* name = dialog.findChild<QLineEdit*>(QStringLiteral("newDocumentNameEdit"));
    if (name != nullptr) {
      name->setText(QStringLiteral(" ... "));
    }
    dialog.accept();
  }));
  CHECK(MainWindowTestAccess::active_session_title(window).startsWith(QStringLiteral("Untitled-")));
}

// GitHub issue 374: Save Preset is enabled only for settings no template or saved preset
// holds; it names the preset and adds it to the Saved group, which restores every field on
// the next open and loses the card on Delete. An older Recent entry without a color mode
// loads as RGB.
void ui_new_document_save_preset_and_reload() {
  NewDocumentSettingsScope scope;
  patchy::ui::MainWindow window;
  show_window(window);

  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("newDocumentSavePresetButton"));
    auto* saved_chip = dialog.findChild<QToolButton*>(QStringLiteral("newDocumentSavedChip"));
    auto* presets = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentPresetList"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentColorModeCombo"));
    auto* background = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentBackgroundCombo"));
    CHECK(save != nullptr && saved_chip != nullptr && presets != nullptr && mode != nullptr && background != nullptr);
    if (save == nullptr || saved_chip == nullptr || presets == nullptr || mode == nullptr || background == nullptr) {
      dialog.reject();
      return;
    }
    // Default (a template) is selected: nothing to save.
    CHECK(!save->isEnabled());
    CHECK(saved_chip->isHidden());
    set_pixel_size(dialog, 1234, 567);
    CHECK(save->isEnabled());
    mode->setCurrentIndex(1);
    background->setCurrentIndex(background->findText(QStringLiteral("Black")));
    QApplication::processEvents();

    bool named = false;
    QTimer::singleShot(0, guarded([&] {
      auto* prompt = qobject_cast<QInputDialog*>(find_top_level_dialog(QStringLiteral("newDocumentSavePresetDialog")));
      CHECK(prompt != nullptr);
      if (prompt == nullptr) {
        return;
      }
      CHECK(prompt->textValue() == QStringLiteral("1234 x 567 px"));
      prompt->setTextValue(QStringLiteral("My Banner"));
      named = true;
      prompt->accept();
    }));
    save->click();
    QApplication::processEvents();
    CHECK(named);
    CHECK(!saved_chip->isHidden() && saved_chip->isChecked());
    CHECK(presets->count() == 1);
    auto* card = card_with_id(*presets, QStringLiteral("user-1"));
    CHECK(card != nullptr && card->text() == QStringLiteral("My Banner") && card->isSelected());
    CHECK(!save->isEnabled());
    save_widget_artifact("issue_374_new_document_saved_preset", dialog);
    // Any change makes the settings custom again; changing back matches the preset.
    background->setCurrentIndex(background->findText(QStringLiteral("White")));
    QApplication::processEvents();
    CHECK(save->isEnabled());
    background->setCurrentIndex(background->findText(QStringLiteral("Black")));
    QApplication::processEvents();
    CHECK(!save->isEnabled());
    dialog.reject();
  }));
  const auto stored = QJsonDocument::fromJson(
                          patchy::ui::app_settings().value(QStringLiteral("newDocument/userPresets")).toString().toUtf8())
                          .array();
  CHECK(stored.size() == 1);
  CHECK(stored.size() == 1 && stored.at(0).toObject().value(QStringLiteral("colorMode")).toString() ==
                                  QStringLiteral("cmykProof"));

  // Reopened: the Saved group (picked last) holds the preset, which restores every field.
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* saved_chip = dialog.findChild<QToolButton*>(QStringLiteral("newDocumentSavedChip"));
    auto* presets = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentPresetList"));
    auto* width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentWidthSpin"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentColorModeCombo"));
    auto* background = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentBackgroundCombo"));
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("newDocumentSavePresetButton"));
    CHECK(saved_chip != nullptr && presets != nullptr && width != nullptr && mode != nullptr && background != nullptr &&
          save != nullptr);
    if (saved_chip == nullptr || presets == nullptr || width == nullptr || mode == nullptr || background == nullptr ||
        save == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(!saved_chip->isHidden() && saved_chip->isChecked());
    auto* card = card_with_id(*presets, QStringLiteral("user-1"));
    CHECK(card != nullptr);
    if (card != nullptr) {
      presets->setCurrentItem(card);
      QApplication::processEvents();
    }
    CHECK(width->value() == 1234);
    CHECK(mode->currentIndex() == 1);
    CHECK(background->currentText() == QStringLiteral("Black"));
    CHECK(!save->isEnabled());
    // Delete (the grid's Delete and Backspace shortcut) removes the card; with no saved
    // presets left the chip hides.
    auto* remove = presets->findChild<QAction*>(QStringLiteral("newDocumentDeleteCurrentPresetAction"));
    CHECK(remove != nullptr);
    if (remove == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(remove->shortcuts().contains(QKeySequence(Qt::Key_Delete)));
    CHECK(remove->shortcuts().contains(QKeySequence(Qt::Key_Backspace)));
    CHECK(remove->shortcutContext() == Qt::WidgetShortcut);
    remove->trigger();
    QApplication::processEvents();
    CHECK(card_with_id(*presets, QStringLiteral("user-1")) == nullptr);
    CHECK(saved_chip->isHidden());
    // The settings stay, now custom, so they can be saved again.
    CHECK(save->isEnabled());
    // Templates are never deleted.
    if (auto* screen_chip = dialog.findChild<QToolButton*>(QStringLiteral("newDocumentScreenChip")); screen_chip) {
      CHECK(screen_chip->isChecked());
      const auto before = presets->count();
      presets->setCurrentRow(0);
      remove->trigger();
      QApplication::processEvents();
      CHECK(presets->count() == before);
    }
    dialog.reject();
  }));
  CHECK(QJsonDocument::fromJson(
            patchy::ui::app_settings().value(QStringLiteral("newDocument/userPresets")).toString().toUtf8())
            .array()
            .isEmpty());

  // A Recent entry from before Color Mode existed opens as RGB.
  patchy::ui::app_settings().setValue(
      QStringLiteral("newDocument/recent"),
      QStringLiteral(R"([{"w":300,"h":200,"ppi":72,"unit":"px","resolutionUnit":0,"background":"#ffffffff","bits":8,"artboards":false}])"));
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    auto* width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentWidthSpin"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("newDocumentColorModeCombo"));
    CHECK(width != nullptr && width->value() == 300);
    CHECK(mode != nullptr && mode->currentIndex() == 0);
    dialog.reject();
  }));
}

// GitHub issue 497: the group chips stay on one row beside the search field at the dialog's
// opening and minimum widths (the Saved chip showing too); the field labels end in a colon
// and share one left edge; the summary starts at the fields' left edge with Save to its left,
// in the label column.
void ui_new_document_layout_lines_up_labels_fields_and_summary() {
  NewDocumentSettingsScope scope;
  patchy::ui::app_settings().setValue(
      QStringLiteral("newDocument/userPresets"),
      QStringLiteral(R"([{"id":"user-1","name":"Banner","w":1234,"h":567,"ppi":72}])"));
  patchy::ui::MainWindow window;
  show_window(window);
  // Two Recent cards, as on a machine that has created documents.
  for (const auto& size : {std::pair{800, 600}, std::pair{1920, 1080}}) {
    accept_new_document_dialog(size.first, size.second);
    require_action(window, "fileNewAction")->trigger();
    QApplication::processEvents();
  }
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    QApplication::processEvents();
    auto* search = dialog.findChild<QLineEdit*>(QStringLiteral("newDocumentSearchEdit"));
    auto* recent = dialog.findChild<QListWidget*>(QStringLiteral("newDocumentRecentList"));
    auto* chip_row = dialog.findChild<QWidget*>(QStringLiteral("newDocumentChipRow"));
    auto* name = dialog.findChild<QLineEdit*>(QStringLiteral("newDocumentNameEdit"));
    auto* width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("newDocumentWidthSpin"));
    auto* summary = dialog.findChild<QLabel*>(QStringLiteral("newDocumentSummaryLabel"));
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("newDocumentSavePresetButton"));
    auto* create = dialog.findChild<QPushButton*>(QStringLiteral("newDocumentCreateButton"));
    auto* cancel = dialog.findChild<QPushButton*>(QStringLiteral("newDocumentCancelButton"));
    CHECK(search != nullptr && recent != nullptr && chip_row != nullptr && name != nullptr && width != nullptr &&
          summary != nullptr && save != nullptr && create != nullptr);
    if (search == nullptr || recent == nullptr || recent->count() != 2 || chip_row == nullptr || name == nullptr ||
        width == nullptr || summary == nullptr || save == nullptr || create == nullptr) {
      CHECK(recent != nullptr && recent->count() == 2);
      dialog.reject();
      return;
    }
    const auto in_dialog = [&dialog](const QWidget* widget) {
      return QRect(widget->mapTo(&dialog, QPoint(0, 0)), widget->size());
    };
    const auto check_top_row = [&] {
      int chip_top = -1;
      int shown = 0;
      bool one_row = true;
      for (auto* chip : chip_row->findChildren<QToolButton*>()) {
        if (!chip->property("newDocumentChip").toBool() || chip->isHidden()) {
          continue;
        }
        ++shown;
        one_row = one_row && (chip_top < 0 || chip->y() == chip_top);
        chip_top = chip->y();
        CHECK(in_dialog(chip).right() < dialog.width());
      }
      CHECK(shown == 8);
      CHECK(one_row);
      CHECK(in_dialog(search).right() < in_dialog(chip_row).left());
      CHECK(search->width() <= 400);
      // The Name field sits halfway between the list frame's top (plus the grid's 2 px base margin)
      // and the top of the first Recent card (4 is the card's inset in its cell).
      const int first_card_top = in_dialog(recent).top() + recent->visualItemRect(recent->item(0)).top() + 4;
      const int base_top = in_dialog(recent->parentWidget()).top() + 2;
      CHECK(std::abs(in_dialog(name).top() - (base_top + first_card_top) / 2) <= 1);
    };
    check_top_row();

    // Labels: one left edge, each ending in a colon.
    QSet<int> label_lefts;
    int labels = 0;
    for (const auto& text : {QStringLiteral("Name:"), QStringLiteral("Width:"), QStringLiteral("Height:"),
                             QStringLiteral("Resolution:"), QStringLiteral("Background:"), QStringLiteral("Color Mode:"),
                             QStringLiteral("Color Profile:")}) {
      for (auto* label : dialog.findChildren<QLabel*>()) {
        if (label->text() == text) {
          ++labels;
          label_lefts.insert(in_dialog(label).left());
          CHECK((label->alignment() & Qt::AlignRight) == 0);
        }
      }
    }
    CHECK(labels == 7);
    CHECK(label_lefts.size() == 1);

    // The summary starts at the fields' left edge; Save sits in the label column, left of it.
    CHECK(in_dialog(summary).left() == in_dialog(name).left());
    CHECK(in_dialog(summary).left() == in_dialog(width).left());
    CHECK(label_lefts.size() == 1 && in_dialog(save).left() == *label_lefts.begin());
    CHECK(in_dialog(save).right() < in_dialog(name).left());
    CHECK(std::abs(in_dialog(save).top() - in_dialog(summary).top()) <= 4);
    CHECK(in_dialog(create).top() > in_dialog(summary).bottom());
    // The buttons no longer widen the settings column: Cancel ends where the fields end.
    CHECK(cancel != nullptr && in_dialog(cancel).right() == in_dialog(name).right());
    save_widget_artifact("issue_497_new_document_layout", dialog);

    dialog.resize(dialog.minimumSizeHint());
    QApplication::processEvents();
    check_top_row();
    dialog.reject();
  }));
}

// GitHub issue 862: the search field's hint names its shortcut with the platform's modifier
// name (Ctrl+F, Cmd+F on macOS), and the field is wide enough to show the whole hint, in English
// and in the long German and Russian translations, at the dialog's opening and minimum widths,
// with every chip still on one row inside the dialog.
void ui_new_document_search_hint_names_the_shortcut() {
  NewDocumentSettingsScope scope;
  LanguageRestorer language_restorer;
  patchy::ui::MainWindow window;
  show_window(window);
  for (const auto* language : {"en", "de", "ru"}) {
    patchy::ui::LocalizationManager::instance().set_language(QString::fromLatin1(language), false);
    QApplication::processEvents();
    // The key's name is translated too (Russian spells macOS's Command key in Cyrillic).
    const QString shortcut = patchy::ui::resolve_modifier_names(QStringLiteral("%CTRL%+F"));
    CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
      QApplication::processEvents();
      auto* search = dialog.findChild<QLineEdit*>(QStringLiteral("newDocumentSearchEdit"));
      auto* chip_row = dialog.findChild<QWidget*>(QStringLiteral("newDocumentChipRow"));
      CHECK(search != nullptr && chip_row != nullptr);
      if (search == nullptr || chip_row == nullptr) {
        dialog.reject();
        return;
      }
      const QString hint = search->placeholderText();
      CHECK(hint.contains(shortcut));
      CHECK(!hint.contains(QStringLiteral("%CTRL%")));
      if (std::string_view(language) == "en") {
        CHECK(hint == QStringLiteral("Search all templates (") + shortcut + QLatin1Char(')'));
      }
      CHECK(search->minimumWidth() >= 240);
      const auto in_dialog = [&dialog](const QWidget* widget) {
        return QRect(widget->mapTo(&dialog, QPoint(0, 0)), widget->size());
      };
      const auto check_top_row = [&] {
        CHECK(search->width() >= 240);
        // The whole hint fits beside the frame, padding and the clear button's spot.
        CHECK(search->fontMetrics().horizontalAdvance(hint) + 36 <= search->width());
        CHECK(in_dialog(search).right() < in_dialog(chip_row).left());
        int chip_top = -1;
        bool one_row = true;
        for (auto* chip : chip_row->findChildren<QToolButton*>()) {
          if (!chip->property("newDocumentChip").toBool() || chip->isHidden()) {
            continue;
          }
          one_row = one_row && (chip_top < 0 || chip->y() == chip_top);
          chip_top = chip->y();
          CHECK(in_dialog(chip).right() < dialog.width());
          CHECK(chip->width() >= chip->sizeHint().width());
        }
        CHECK(one_row);
      };
      check_top_row();
      save_widget_artifact(std::string("issue_862_new_document_search_") + language, dialog);
      dialog.resize(dialog.minimumSizeHint());
      QApplication::processEvents();
      check_top_row();
      dialog.reject();
    }));
  }
}

// Keyboard order (GitHub issue 862): the dialog opens in Width with its number selected; Tab
// and Shift+Tab follow the layout top to bottom; the chips are one Tab stop that Left, Right,
// Home and End move through, checking each chip at once; a card list reached by Tab gets a
// current card with a focus ring, without changing the settings.
void ui_new_document_tab_order_follows_the_layout() {
  NewDocumentSettingsScope scope;
  // Tab reaches buttons and lists only under "all controls" (macOS defaults to text fields).
  auto* hints = QGuiApplication::styleHints();
  const auto tab_behavior = hints->tabFocusBehavior();
  hints->setTabFocusBehavior(Qt::TabFocusAllControls);
  patchy::ui::MainWindow window;
  show_window(window);
  // One Recent card, so the Recent row is a Tab stop and the template grid has no current card.
  accept_new_document_dialog(800, 600);
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    dialog.activateWindow();
    QApplication::processEvents();
    const auto find = [&dialog](const char* object_name) {
      auto* widget = dialog.findChild<QWidget*>(QLatin1String(object_name));
      CHECK(widget != nullptr);
      return widget;
    };
    auto* search = find("newDocumentSearchEdit");
    auto* recent = qobject_cast<QListWidget*>(find("newDocumentRecentList"));
    auto* presets = qobject_cast<QListWidget*>(find("newDocumentPresetList"));
    auto* width = qobject_cast<QDoubleSpinBox*>(find("newDocumentWidthSpin"));
    auto* summary = qobject_cast<QLabel*>(find("newDocumentSummaryLabel"));
    auto* chip_row = find("newDocumentChipRow");
    if (search == nullptr || recent == nullptr || presets == nullptr || width == nullptr || summary == nullptr ||
        chip_row == nullptr) {
      dialog.reject();
      return;
    }

    // Opens in Width, the number selected, so a size can be typed at once.
    CHECK(dialog.focusWidget() == width);
    auto* width_edit = width->findChild<QLineEdit*>();
    CHECK(width_edit != nullptr && width_edit->hasSelectedText() && width_edit->selectedText() == width_edit->text());

    std::vector<QToolButton*> chips;
    for (auto* chip : chip_row->findChildren<QToolButton*>()) {
      if (chip->property("newDocumentChip").toBool() && !chip->isHidden()) {
        chips.push_back(chip);
      }
    }
    std::sort(chips.begin(), chips.end(), [](QToolButton* a, QToolButton* b) { return a->x() < b->x(); });
    CHECK(chips.size() >= 7);
    const auto checked_chip = [&chips]() -> QToolButton* {
      const auto found = std::find_if(chips.begin(), chips.end(), [](QToolButton* chip) { return chip->isChecked(); });
      return found != chips.end() ? *found : nullptr;
    };
    const auto one_chip_stop = [&chips, &checked_chip] {
      const auto stops = std::count_if(chips.begin(), chips.end(),
                                       [](QToolButton* chip) { return (chip->focusPolicy() & Qt::TabFocus) != 0; });
      return stops == 1 && checked_chip() != nullptr && (checked_chip()->focusPolicy() & Qt::TabFocus) != 0;
    };
    CHECK(one_chip_stop());
    CHECK(recent->count() == 1 && recent->currentItem() != nullptr && presets->currentItem() == nullptr);

    // The layout's order, every enabled, shown control; one chip.
    std::vector<QWidget*> expected{search, checked_chip(), recent, presets};
    for (const char* object_name :
         {"newDocumentNameEdit", "newDocumentWidthSpin", "newDocumentUnitCombo", "newDocumentHeightSpin",
          "newDocumentSwapDimensionsButton", "newDocumentResolutionSpin", "newDocumentResolutionUnitCombo",
          "newDocumentBackgroundCombo", "newDocumentBackgroundSwatch", "newDocumentColorModeCombo",
          "newDocumentBitDepthCombo", "newDocumentEmptyLayerCheck", "newDocumentArtboardsCheck",
          "newDocumentSavePresetButton", "newDocumentCreateButton", "newDocumentCancelButton"}) {
      auto* widget = find(object_name);
      if (widget != nullptr && widget->isVisible() && widget->isEnabled()) {
        expected.push_back(widget);
      }
    }
    CHECK(expected.size() >= 18);
    const auto focus_is = [&dialog](QWidget* widget) {
      auto* focused = dialog.focusWidget();
      return focused != nullptr && widget != nullptr && (focused == widget || widget->isAncestorOf(focused));
    };
    const auto press = [&dialog](int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
      QTest::keyClick(dialog.focusWidget(), static_cast<Qt::Key>(key), modifiers);
      QApplication::processEvents();
    };
    const auto summary_before = summary->text();

    search->setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    for (std::size_t index = 1; index < expected.size(); ++index) {
      press(Qt::Key_Tab);
      if (!focus_is(expected[index])) {
        std::cerr << "Tab step " << index << ": expected " << expected[index]->objectName().toStdString() << ", got "
                  << (dialog.focusWidget() != nullptr ? dialog.focusWidget()->objectName().toStdString() : "none")
                  << '\n';
        CHECK(false);
        break;
      }
      if (expected[index] == presets) {
        // A current card without a pick: the Recent card still holds the settings.
        CHECK(presets->currentItem() != nullptr && !presets->currentItem()->isSelected());
        CHECK(presets->currentItem() == presets->item(0));
        CHECK(recent->currentItem() != nullptr && recent->currentItem()->isSelected());
        CHECK(summary->text() == summary_before);
        // The focus ring around that card, in the theme's focus-ring color.
        const auto shot = presets->viewport()->grab().toImage();
        const auto cell = presets->visualItemRect(presets->item(0));
        const QColor ring = shot.pixelColor(cell.left() + 2, cell.center().y());
        const QColor want = patchy::ui::theme().dlg_focus_ring;
        CHECK(std::abs(ring.red() - want.red()) <= 48 && std::abs(ring.green() - want.green()) <= 48 &&
              std::abs(ring.blue() - want.blue()) <= 48);
        save_widget_artifact("issue_862_new_document_focused_card", dialog);
      }
    }
    // Past Cancel, Tab wraps to the search field; Shift+Tab walks the same order back.
    press(Qt::Key_Tab);
    CHECK(focus_is(search));
    press(Qt::Key_Tab, Qt::ShiftModifier);
    CHECK(focus_is(expected.back()));
    for (auto index = static_cast<std::ptrdiff_t>(expected.size()) - 2; index >= 0; --index) {
      press(Qt::Key_Tab, Qt::ShiftModifier);
      auto* want = expected[static_cast<std::size_t>(index)];
      if (!focus_is(want)) {
        std::cerr << "Shift+Tab step " << index << ": expected " << want->objectName().toStdString() << ", got "
                  << (dialog.focusWidget() != nullptr ? dialog.focusWidget()->objectName().toStdString() : "none")
                  << '\n';
        CHECK(false);
        break;
      }
    }
    CHECK(summary->text() == summary_before);

    // The chips: Right checks the next chip at once and focus follows; Left goes back; End and
    // Home jump to the ends. The Tab stop moves with the check.
    search->setFocus(Qt::TabFocusReason);
    press(Qt::Key_Tab);
    auto* start = checked_chip();
    CHECK(start != nullptr && focus_is(start));
    const auto start_index = std::find(chips.begin(), chips.end(), start) - chips.begin();
    press(Qt::Key_Right);
    auto* right = chips[static_cast<std::size_t>((start_index + 1) % static_cast<std::ptrdiff_t>(chips.size()))];
    CHECK(right->isChecked() && focus_is(right) && one_chip_stop());
    press(Qt::Key_Left);
    CHECK(start->isChecked() && focus_is(start) && one_chip_stop());
    press(Qt::Key_End);
    CHECK(chips.back()->isChecked() && focus_is(chips.back()) && one_chip_stop());
    press(Qt::Key_Home);
    CHECK(chips.front()->isChecked() && focus_is(chips.front()) && one_chip_stop());
    // From the chips, Tab goes on to the Recent row in one press.
    press(Qt::Key_Tab);
    CHECK(focus_is(recent));
    press(Qt::Key_Tab, Qt::ShiftModifier);
    CHECK(focus_is(chips.front()));
    dialog.reject();
  }));
  hints->setTabFocusBehavior(tab_behavior);
}

// Every Tab stop shows that it has focus (GitHub issue 862 follow-up: the Swap width and height
// button showed nothing). Each stop is drawn once with the focus elsewhere and once focused by
// Tab; the two must differ around it. The swap button's border turns the fields' focus color.
void ui_new_document_every_tab_stop_shows_a_focus_mark() {
  NewDocumentSettingsScope scope;
  auto* hints = QGuiApplication::styleHints();
  const auto tab_behavior = hints->tabFocusBehavior();
  hints->setTabFocusBehavior(Qt::TabFocusAllControls);
  patchy::ui::MainWindow window;
  show_window(window);
  // One Recent card, so the Recent row is a Tab stop too.
  accept_new_document_dialog(800, 600);
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    dialog.activateWindow();
    QApplication::processEvents();
    auto* search = dialog.findChild<QWidget*>(QStringLiteral("newDocumentSearchEdit"));
    auto* name = dialog.findChild<QWidget*>(QStringLiteral("newDocumentNameEdit"));
    auto* swap = dialog.findChild<QWidget*>(QStringLiteral("newDocumentSwapDimensionsButton"));
    CHECK(search != nullptr && name != nullptr && swap != nullptr);
    if (search == nullptr || name == nullptr || swap == nullptr) {
      dialog.reject();
      return;
    }
    // The stops in Tab order, from the search field round to it again.
    std::vector<QWidget*> stops{search};
    search->setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    for (int guard = 0; guard < 64; ++guard) {
      QTest::keyClick(dialog.focusWidget(), Qt::Key_Tab);
      QApplication::processEvents();
      auto* focused = dialog.focusWidget();
      if (focused == nullptr || focused == search) {
        break;
      }
      stops.push_back(focused);
    }
    CHECK(stops.size() >= 18);
    CHECK(std::find(stops.begin(), stops.end(), swap) != stops.end());
    const auto shot_around = [&dialog](QWidget* widget) {
      const QRect area(widget->mapTo(&dialog, QPoint(0, 0)), widget->size());
      return dialog.grab(area.adjusted(-3, -3, 3, 3)).toImage().convertToFormat(QImage::Format_RGB32);
    };
    int unmarked = 0;
    bool swap_in_focus_color = false;
    // The walk above pressed real keys and nothing below clicks, so a Tab-reason focus marks
    // (a focus mark counts only after a key press).
    for (auto* stop : stops) {
      // Away: a text field apart from the stop, so only the stop's own focus state changes.
      auto* away = stop == search ? name : search;
      away->setFocus(Qt::TabFocusReason);
      QApplication::processEvents();
      const auto unfocused = shot_around(stop);
      stop->setFocus(Qt::TabFocusReason);
      QApplication::processEvents();
      const auto focused = shot_around(stop);
      int changed = 0;
      for (int y = 0; y < focused.height() && y < unfocused.height(); ++y) {
        for (int x = 0; x < focused.width() && x < unfocused.width(); ++x) {
          changed += focused.pixel(x, y) != unfocused.pixel(x, y) ? 1 : 0;
        }
      }
      if (changed < 8) {
        std::cerr << "no focus mark on " << stop->objectName().toStdString() << " (" << changed
                  << " pixels change)\n";
        ++unmarked;
      }
      if (stop == swap) {
        // The left border, halfway down, in the focus color the fields use.
        const auto shot = swap->grab().toImage();
        const QColor edge = shot.pixelColor(0, shot.height() / 2);
        const QColor want = patchy::ui::theme().primary_border;
        swap_in_focus_color = std::abs(edge.red() - want.red()) <= 24 &&
                              std::abs(edge.green() - want.green()) <= 24 &&
                              std::abs(edge.blue() - want.blue()) <= 24;
        save_widget_artifact("issue_862_new_document_swap_focused", dialog);
      }
      if (stop->objectName() == QStringLiteral("newDocumentEmptyLayerCheck")) {
        save_widget_artifact("issue_862_new_document_check_focused", dialog);
      } else if (stop->objectName() == QStringLiteral("newDocumentCreateButton")) {
        save_widget_artifact("issue_862_new_document_create_focused", dialog);
      }
    }
    CHECK(unmarked == 0);
    CHECK(swap_in_focus_color);
    dialog.reject();
  }));
  hints->setTabFocusBehavior(tab_behavior);
}

// Leaving and coming back to the application, as the window system reports it: the state goes
// inactive, a Patchy window gets activation, then the state goes active again.
void leave_and_return_to(QWidget& activated) {
  QApplicationStateChangeEvent leave(Qt::ApplicationInactive);
  QCoreApplication::sendEvent(qApp, &leave);
  activated.activateWindow();
  QApplication::processEvents();
  QApplicationStateChangeEvent back(Qt::ApplicationActive);
  QCoreApplication::sendEvent(qApp, &back);
}

// Alt+Tab back to Patchy while New Document is open (GitHub issue 862 follow-up): KWin hands
// activation to the main window; run_non_modal_dialog gives it back to the dialog the user left
// from, with its focus field. Left from the main window, the main window keeps it.
void ui_non_modal_dialog_takes_back_activation_after_alt_tab() {
  NewDocumentSettingsScope scope;
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    dialog.activateWindow();
    QApplication::processEvents();
    CHECK(QApplication::activeWindow() == &dialog);
    auto* field = dialog.focusWidget();
    CHECK(field != nullptr);

    leave_and_return_to(window);
    CHECK(QApplication::activeWindow() == &window);
    CHECK(process_events_until([&dialog] { return QApplication::activeWindow() == &dialog; }, 2000));
    CHECK(dialog.focusWidget() == field && field != nullptr && field->hasFocus());
    // Once only: no second hand-over follows.
    process_events_for(patchy::ui::kNonModalDialogReturnDelayMs + 100);
    CHECK(QApplication::activeWindow() == &dialog);

    // Left from the main window (the user clicked it under the dialog first): it stays active.
    window.activateWindow();
    QApplication::processEvents();
    CHECK(QApplication::activeWindow() == &window);
    leave_and_return_to(window);
    process_events_for(patchy::ui::kNonModalDialogReturnDelayMs + 150);
    CHECK(QApplication::activeWindow() == &window);
    CHECK(dialog.isVisible());
    dialog.reject();
  }));
}

// A click into the main window brings Patchy back (a click on the canvas under a filter dialog or
// New Document): activation stays where the click put it, and the dialog stays open.
void ui_non_modal_dialog_keeps_activation_after_a_canvas_click() {
  NewDocumentSettingsScope scope;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  CHECK(canvas != nullptr);
  CHECK(with_new_document_dialog(window, [&](QDialog& dialog) {
    if (canvas == nullptr) {
      dialog.reject();
      return;
    }
    dialog.activateWindow();
    QApplication::processEvents();
    CHECK(QApplication::activeWindow() == &dialog);

    leave_and_return_to(window);
    const QPoint middle = canvas->rect().center();
    send_mouse(*canvas, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, middle, Qt::LeftButton, Qt::NoButton);
    process_events_for(patchy::ui::kNonModalDialogReturnDelayMs + 150);
    CHECK(QApplication::activeWindow() == &window);
    CHECK(dialog.isVisible());

    // KWin on Wayland delivers the click before the application turns active.
    dialog.activateWindow();
    QApplication::processEvents();
    CHECK(QApplication::activeWindow() == &dialog);
    QApplicationStateChangeEvent leave(Qt::ApplicationInactive);
    QCoreApplication::sendEvent(qApp, &leave);
    send_mouse(*canvas, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton);
    window.activateWindow();
    QApplication::processEvents();
    QApplicationStateChangeEvent back(Qt::ApplicationActive);
    QCoreApplication::sendEvent(qApp, &back);
    send_mouse(*canvas, QEvent::MouseButtonRelease, middle, Qt::LeftButton, Qt::NoButton);
    process_events_for(patchy::ui::kNonModalDialogReturnDelayMs + 150);
    CHECK(QApplication::activeWindow() == &window);
    CHECK(dialog.isVisible());
    dialog.reject();
  }));
}

// app.newDocument's name and colorMode options.
void ui_script_new_document_options() {
  NewDocumentSettingsScope scope;
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("new-document-options");
  (void)host.run_source(QStringLiteral(R"JS(
    var plain = app.newDocument(20, 10);
    if (plain.name !== 'Untitled') throw Error('default name ' + plain.name);
    if (plain.cmykProof) throw Error('plain document in CMYK Proof');
    var named = app.newDocument(20, 10, {name: 'Café: art?', colorMode: 'cmykProof'});
    if (named.name !== 'Café art') throw Error('name ' + named.name);
    if (!named.cmykProof) throw Error('not CMYK Proof');
    var refused = 0;
    var before = app.documents.length;
    try { app.newDocument(20, 10, {colorMode: 'lab'}); } catch (e) { refused++; }
    try { app.newDocument(20, 10, {name: '<>'}); } catch (e) { refused++; }
    if (refused !== 2) throw Error('refused ' + refused);
    if (app.documents.length !== before) throw Error('a refused call created a document');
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

std::vector<patchy::test::TestCase> new_document_options_ui_tests() {
  return {
      {"ui_new_document_color_mode_creates_cmyk_proof", ui_new_document_color_mode_creates_cmyk_proof},
      {"ui_new_document_color_mode_needs_a_cmyk_profile", ui_new_document_color_mode_needs_a_cmyk_profile},
      {"ui_new_document_empty_layer_preference", ui_new_document_empty_layer_preference},
      {"ui_new_document_every_tab_stop_shows_a_focus_mark", ui_new_document_every_tab_stop_shows_a_focus_mark},
      {"ui_new_document_empty_layer_checkbox", ui_new_document_empty_layer_checkbox},
      {"ui_new_document_layout_lines_up_labels_fields_and_summary",
       ui_new_document_layout_lines_up_labels_fields_and_summary},
      {"ui_new_document_name_reaches_tab_and_save_as", ui_new_document_name_reaches_tab_and_save_as},
      {"ui_new_document_save_preset_and_reload", ui_new_document_save_preset_and_reload},
      {"ui_new_document_search_hint_names_the_shortcut", ui_new_document_search_hint_names_the_shortcut},
      {"ui_new_document_tab_order_follows_the_layout", ui_new_document_tab_order_follows_the_layout},
      {"ui_new_document_templates_show_their_unit", ui_new_document_templates_show_their_unit},
      {"ui_non_modal_dialog_keeps_activation_after_a_canvas_click", ui_non_modal_dialog_keeps_activation_after_a_canvas_click},
      {"ui_non_modal_dialog_takes_back_activation_after_alt_tab", ui_non_modal_dialog_takes_back_activation_after_alt_tab},
      {"ui_script_new_document_options", ui_script_new_document_options},
  };
}
