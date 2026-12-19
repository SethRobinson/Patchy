// PDF Options' presets with downsampling, layers kept for reopening and the open password
// (GitHub issue 832; docs/pdf.md "Presets and downsampling" and "Finishing pass",
// docs/pdf-photoshop-layers.md "Writing"), its Images section with Compression and JPEG 2000
// (832 follow-up, docs/pdf.md "Image compression"), the missing-font line (831 follow-up) and
// its fit on a short screen (831 follow-up 2).
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "formats/pdf_document_io.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_photoshop_layers.hpp"
#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/image_save_options_dialog.hpp"
#include "ui/multipage_pdf_export_dialog.hpp"
#include "ui/pdf_import.hpp"
#include "ui/pdf_export.hpp"
#include "ui/qt_paths.hpp"
#include "test_harness.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSettings>
#include <QStyle>
#include <QStyleOptionButton>
#include <QTemporaryDir>
#include <memory>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

// Every settings key the dialog writes, put back afterwards.
struct PdfOptionSettings {
  SettingsValueRestorer preset{QStringLiteral("saveOptions/pdfPreset")};
  SettingsValueRestorer quality{QStringLiteral("saveOptions/pdfImageQuality")};
  SettingsValueRestorer compression{QStringLiteral("saveOptions/pdfImageCompression")};
  SettingsValueRestorer lossless{QStringLiteral("saveOptions/pdfLossless")};
  SettingsValueRestorer downsample{QStringLiteral("saveOptions/pdfDownsamplePpi")};
  SettingsValueRestorer reopen{QStringLiteral("saveOptions/pdfKeepLayersForReopening")};
  SettingsValueRestorer source{QStringLiteral("exportOptions/multiPagePdfSource")};
  SettingsValueRestorer editable{QStringLiteral("exportOptions/multiPagePdfEditableLayers")};
  PdfOptionSettings() {
    auto settings = patchy::ui::app_settings();
    for (const auto* key : {"saveOptions/pdfPreset", "saveOptions/pdfImageQuality", "saveOptions/pdfLossless",
                            "saveOptions/pdfDownsamplePpi", "saveOptions/pdfKeepLayersForReopening",
                            "saveOptions/pdfImageCompression"}) {
      settings.remove(QLatin1String(key));
    }
  }
};

patchy::ui::PdfOptionsDialogContext save_as_context() {
  patchy::ui::PdfOptionsDialogContext context;
  context.title = QStringLiteral("PDF Options");
  context.accept_text = QStringLiteral("Save");
  context.default_source = patchy::ui::MultiPagePdfSource::Canvas;
  context.top_level_group_count = 2;
  return context;
}

template <typename Widget>
Widget* child(QDialog& dialog, const char* name) {
  auto* widget = dialog.findChild<Widget*>(QLatin1String(name));
  CHECK(widget != nullptr);
  return widget;
}

// A preset sets the downsampling and the quality together, both still editable; Custom
// remembers its own values and brings them back; an install that chose a quality before
// presets keeps it as Custom.
void ui_pdf_options_presets_set_quality_and_downsampling() {
  PdfOptionSettings restore;
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("print"));
  patchy::ui::app_settings().setValue(QStringLiteral("saveOptions/pdfImageQuality"), QStringLiteral("lossless"));
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("custom"));
  patchy::ui::app_settings().remove(QStringLiteral("saveOptions/pdfImageQuality"));

  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* compression = child<QComboBox>(dialog, "multiPagePdfCompressionCombo");
    auto* quality = child<QComboBox>(dialog, "multiPagePdfImageQualityCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    if (preset == nullptr || compression == nullptr || quality == nullptr || downsample == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(preset->count() == 4);
    CHECK(preset->currentData().toString() == QStringLiteral("print"));
    // Every image setting stays editable under a named preset (GitHub issue 832).
    CHECK(compression->isEnabled() && quality->isEnabled() && downsample->isEnabled());
    CHECK(compression->currentData().toString() == QStringLiteral("jpeg"));
    CHECK(quality->currentData().toString() == QStringLiteral("high"));
    CHECK(downsample->currentData().toInt() == 0);
    preset->setCurrentIndex(preset->findData(QStringLiteral("smallest")));
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("smallest"));
    CHECK(quality->currentData().toString() == QStringLiteral("medium"));
    CHECK(downsample->currentData().toInt() == 150);
    CHECK(quality->isEnabled());
    preset->setCurrentIndex(preset->findData(QStringLiteral("custom")));
    QApplication::processEvents();
    CHECK(quality->isEnabled() && downsample->isEnabled());
    // Custom brings back its own values: none stored yet, so the defaults.
    CHECK(compression->currentData().toString() == QStringLiteral("jpeg"));
    CHECK(quality->currentData().toString() == QStringLiteral("high"));
    CHECK(downsample->currentData().toInt() == 0);
    downsample->setCurrentIndex(downsample->findData(200));
    compression->setCurrentIndex(compression->findData(QStringLiteral("zip")));
    QApplication::processEvents();
    // Lossless has no quality level.
    CHECK(compression->isEnabled() && !quality->isEnabled());
    patchy::test::ui::save_widget_artifact("ui_pdf_options_832_custom_preset", dialog);
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw);
  CHECK(choice.has_value());
  if (choice.has_value()) {
    CHECK(choice->options.downsample_ppi == 200);
    CHECK(choice->options.lossless);
    CHECK(!choice->options.photoshop_layers);
    CHECK(choice->options.open_password.isEmpty());
  }
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("custom"));
  CHECK(patchy::ui::stored_pdf_downsample_ppi() == 200);
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("zip"));

  // A named preset wins over the stored Custom values, and they stay for Custom.
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    if (preset == nullptr || downsample == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(downsample->currentData().toInt() == 200);
    preset->setCurrentIndex(preset->findData(QStringLiteral("standard")));
    saw = true;
    dialog.accept();
  });
  const auto standard = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw && standard.has_value());
  if (standard.has_value()) {
    CHECK(standard->options.downsample_ppi == 300);
    CHECK(!standard->options.lossless && standard->options.jpeg_quality == 90);
  }
  CHECK(patchy::ui::stored_pdf_downsample_ppi() == 200);
  // The Custom compression stays too.
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("zip"));
  patchy::ui::ImageSaveOptions save_options;
  patchy::ui::apply_pdf_choice_to_save_options(*standard, save_options);
  CHECK(save_options.pdf_downsample_ppi == 300);
}

// The dialog's height at its width: everything its content asks for, scroll body included.
int pdf_options_content_height(QDialog& dialog) {
  auto* layout = dialog.layout();
  if (layout == nullptr) {
    return 0;
  }
  layout->activate();
  return layout->hasHeightForWidth() ? layout->totalHeightForWidth(dialog.width()) : layout->sizeHint().height();
}

// The whole dialog for a screenshot: on the offscreen 800 x 600 screen the body would scroll.
void save_whole_pdf_options(const std::string& name, QDialog& dialog) {
  dialog.resize(dialog.width(), std::max(dialog.height(), pdf_options_content_height(dialog)));
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact(name, dialog);
}

// PDF Options fits a 1366 x 768 screen at 100% text size (728 px above a taskbar, less a title
// bar) with Security unticked and the rows a layered document with groups and missing fonts
// shows; no file name line and no page count line (follow-up 3). Shorter than its content, the
// body scrolls with the buttons in view (GitHub issue 831, follow-up 2).
void ui_pdf_options_fits_a_short_screen() {
  PdfOptionSettings restore;
  auto context = save_as_context();
  context.hidden_group_count = 1;
  context.missing_font_count = 2;
  context.resolve_missing_fonts = [] { return 2; };
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    QApplication::processEvents();
    save_whole_pdf_options("ui_pdf_options_831_short_screen", dialog);
    constexpr int kAvailableHeight = 728;  // 768 less a 40 px taskbar
    constexpr int kTitleBar = 40;
    const int content = pdf_options_content_height(dialog);
    std::printf("[INFO] PDF Options needs %d x %d at 100%%\n", dialog.width(), content);
    CHECK(content > 0 && content + kTitleBar <= kAvailableHeight);
    CHECK(dialog.width() <= 1366 - 16);
    CHECK(dialog.findChild<QLabel*>(QStringLiteral("multiPagePdfFileLabel")) == nullptr);
    for (const auto* label : dialog.findChildren<QLabel*>()) {
      CHECK(!label->text().contains(QStringLiteral("Stamp.pdf")));
    }
    auto* password = dialog.findChild<QLineEdit*>(QStringLiteral("multiPagePdfPasswordEdit"));
    CHECK(password != nullptr && !password->isVisibleTo(&dialog));
    // Not taller than the screen it is on, offscreen too.
    if (auto* screen = dialog.screen(); screen != nullptr) {
      CHECK(dialog.height() <= screen->availableGeometry().height());
    }

    auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("multiPagePdfBodyScroll"));
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("multiPagePdfExportButton"));
    auto* summary = dialog.findChild<QLabel*>(QStringLiteral("multiPagePdfSummaryLabel"));
    CHECK(scroll != nullptr && save != nullptr && summary != nullptr);
    if (scroll != nullptr && save != nullptr && summary != nullptr) {
      CHECK(scroll->verticalScrollBar()->maximum() == 0);
      // Save is on, so the line that says what keeps it off takes no room.
      CHECK(save->isEnabled() && !summary->isVisibleTo(&dialog));
      // A screen with room for half of it.
      const int squeezed = content / 2;
      dialog.setMinimumHeight(0);
      dialog.setMaximumHeight(squeezed);
      dialog.resize(dialog.width(), squeezed);
      QApplication::processEvents();
      CHECK(dialog.height() <= squeezed);
      CHECK(scroll->verticalScrollBar()->maximum() > 0);
      CHECK(save->isVisible());
      CHECK(dialog.rect().contains(QRect(save->mapTo(&dialog, QPoint(0, 0)), save->size())));
      // Nothing is squeezed sideways: no horizontal scrolling.
      CHECK(scroll->horizontalScrollBar()->maximum() == 0);
      patchy::test::ui::save_widget_artifact("ui_pdf_options_831_squeezed", dialog);
      dialog.setMaximumHeight(QWIDGETSIZE_MAX);
    }
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
  CHECK(saw);
}

// Security shows only its check box; ticking it shows Password, Confirm and the note and
// grows the dialog, unticking hides them and gives the height back (831 follow-up 2).
void ui_pdf_options_password_fields_show_when_ticked() {
  PdfOptionSettings restore;
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* check = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
    auto* password = child<QLineEdit>(dialog, "multiPagePdfPasswordEdit");
    auto* confirm = child<QLineEdit>(dialog, "multiPagePdfPasswordConfirmEdit");
    auto* note = child<QLabel>(dialog, "multiPagePdfPasswordNote");
    if (check == nullptr || password == nullptr || confirm == nullptr || note == nullptr) {
      dialog.reject();
      return;
    }
    QApplication::processEvents();
    CHECK(check->isVisible() && !check->isChecked());
    CHECK(!password->isVisibleTo(&dialog) && !confirm->isVisibleTo(&dialog) && !note->isVisibleTo(&dialog));
    const int unticked_content = pdf_options_content_height(dialog);
    const int unticked_height = dialog.height();
    check->setChecked(true);
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(password->isVisible() && confirm->isVisible() && note->isVisible());
    const int ticked_content = pdf_options_content_height(dialog);
    CHECK(ticked_content > unticked_content);
    CHECK(dialog.height() >= unticked_height);
    if (auto* screen = dialog.screen(); screen != nullptr) {
      // Grown to the content, or to the screen when the content is taller.
      CHECK(dialog.height() >= std::min(ticked_content, screen->availableGeometry().height() - 40));
    }
    check->setChecked(false);
    for (int round = 0; round < 4; ++round) {
      QApplication::processEvents();
    }
    CHECK(!password->isVisibleTo(&dialog) && !confirm->isVisibleTo(&dialog));
    CHECK(pdf_options_content_height(dialog) == unticked_content);
    CHECK(dialog.height() == unticked_height);
    check->setChecked(true);
    QApplication::processEvents();
    save_whole_pdf_options("ui_pdf_options_831_password_ticked", dialog);
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, save_as_context()).has_value());
  CHECK(saw);
}

// Pages lists the whole canvas, the groups (their two check boxes under them), the artboards
// (often disabled), then the open documents; the stored source ids keep their meaning (831
// follow-up 2).
void ui_pdf_options_page_choices_put_artboards_after_groups() {
  PdfOptionSettings restore;
  auto context = save_as_context();
  context.hidden_group_count = 1;
  context.documents = {{QStringLiteral("One"), 1}, {QStringLiteral("Two"), 2}};
  context.active_session_id = 1;
  context.default_source.reset();
  patchy::ui::app_settings().setValue(QStringLiteral("exportOptions/multiPagePdfSource"), QStringLiteral("groups"));
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* pages = child<QGroupBox>(dialog, "multiPagePdfPagesGroup");
    if (pages == nullptr || pages->layout() == nullptr) {
      dialog.reject();
      return;
    }
    // Top to bottom in the group (the two group options sit in indented rows of their own).
    const auto top = [&](const char* name) {
      auto* widget = dialog.findChild<QWidget*>(QLatin1String(name));
      CHECK(widget != nullptr && widget->isVisibleTo(&dialog));
      return widget == nullptr ? -1 : widget->mapTo(pages, QPoint(0, 0)).y();
    };
    const int canvas = top("multiPagePdfCanvasRadio");
    const int groups = top("multiPagePdfGroupsRadio");
    const int ungrouped = top("multiPagePdfUngroupedCheck");
    const int hidden = top("multiPagePdfHiddenGroupsCheck");
    const int artboards = top("multiPagePdfArtboardsRadio");
    const int documents = top("multiPagePdfDocumentsRadio");
    CHECK(canvas >= 0 && canvas < groups);
    CHECK(groups < ungrouped && ungrouped < hidden);
    CHECK(hidden < artboards && artboards < documents);
    auto* artboards_radio = child<QRadioButton>(dialog, "multiPagePdfArtboardsRadio");
    auto* groups_radio = child<QRadioButton>(dialog, "multiPagePdfGroupsRadio");
    CHECK(artboards_radio != nullptr && !artboards_radio->isEnabled());
    // The stored "groups" still starts on the groups.
    CHECK(groups_radio != nullptr && groups_radio->isChecked());
    auto* documents_radio = child<QRadioButton>(dialog, "multiPagePdfDocumentsRadio");
    if (documents_radio != nullptr) {
      documents_radio->setChecked(true);
    }
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, context);
  CHECK(saw && choice.has_value());
  if (choice.has_value()) {
    CHECK(choice->source == patchy::ui::MultiPagePdfSource::OpenDocuments);
  }
  CHECK(patchy::ui::app_settings().value(QStringLiteral("exportOptions/multiPagePdfSource")).toString() ==
        QStringLiteral("documents"));
}

// Layers for reopening need one page of the whole canvas; the password must be typed twice
// alike, and nothing of it is stored.
void ui_pdf_options_reopen_layers_and_open_password() {
  PdfOptionSettings restore;
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* reopen = child<QCheckBox>(dialog, "multiPagePdfReopenLayersCheck");
    auto* reopen_note = child<QLabel>(dialog, "multiPagePdfReopenLayersNote");
    auto* editable = child<QCheckBox>(dialog, "multiPagePdfEditableCheck");
    auto* groups = child<QRadioButton>(dialog, "multiPagePdfGroupsRadio");
    auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
    auto* password_check = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
    auto* password = child<QLineEdit>(dialog, "multiPagePdfPasswordEdit");
    auto* confirm = child<QLineEdit>(dialog, "multiPagePdfPasswordConfirmEdit");
    auto* summary = child<QLabel>(dialog, "multiPagePdfSummaryLabel");
    auto* save = child<QPushButton>(dialog, "multiPagePdfExportButton");
    if (reopen == nullptr || reopen_note == nullptr || editable == nullptr || groups == nullptr ||
        canvas == nullptr || password_check == nullptr || password == nullptr || confirm == nullptr ||
        summary == nullptr || save == nullptr) {
      dialog.reject();
      return;
    }
    // Two different options, each saying what it is for.
    CHECK(reopen->isVisible() && editable->isVisible());
    CHECK(reopen->text() != editable->text());
    CHECK(reopen->isEnabled() && !reopen->isChecked());
    CHECK(reopen_note->text().contains(QStringLiteral("Photoshop")));
    groups->setChecked(true);
    QApplication::processEvents();
    CHECK(!reopen->isVisible() && !reopen_note->isVisible());
    canvas->setChecked(true);
    QApplication::processEvents();
    CHECK(reopen->isVisible() && reopen->isEnabled() && reopen_note->isVisible());
    reopen->setChecked(true);

    CHECK(!password->isEnabled() && !confirm->isEnabled());
    password_check->setChecked(true);
    QApplication::processEvents();
    CHECK(password->isEnabled() && password->echoMode() == QLineEdit::Password);
    CHECK(!save->isEnabled());
    password->setText(QStringLiteral("s3cret pass"));
    QApplication::processEvents();
    CHECK(!save->isEnabled());
    CHECK(summary->text().contains(QStringLiteral("not the same")));
    confirm->setText(QStringLiteral("s3cret pass"));
    QApplication::processEvents();
    CHECK(save->isEnabled());
    patchy::test::ui::save_widget_artifact("ui_pdf_options_832_reopen_and_password", dialog);
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw && choice.has_value());
  if (choice.has_value()) {
    CHECK(choice->options.photoshop_layers);
    CHECK(choice->options.open_password == QStringLiteral("s3cret pass"));
  }
  // The choice to keep layers is remembered; the password is in no setting.
  CHECK(patchy::ui::app_settings().value(QStringLiteral("saveOptions/pdfKeepLayersForReopening")).toBool());
  auto settings = patchy::ui::app_settings();
  for (const auto& key : settings.allKeys()) {
    CHECK(!settings.value(key).toString().contains(QStringLiteral("s3cret")));
  }

  // A document Photoshop could not keep layers for says why, and the option stays off.
  // Off and disabled, also where the last answer was on, which stays stored.
  auto context = save_as_context();
  context.reopen_layers_unavailable = QStringLiteral("Not available for a 32-bit document.");
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* reopen = child<QCheckBox>(dialog, "multiPagePdfReopenLayersCheck");
    auto* reopen_note = child<QLabel>(dialog, "multiPagePdfReopenLayersNote");
    if (reopen != nullptr && reopen_note != nullptr) {
      CHECK(reopen->isVisible() && !reopen->isEnabled() && !reopen->isChecked());
      CHECK(reopen_note->isVisible() && reopen_note->text().contains(QStringLiteral("32-bit")));
    }
    saw = true;
    dialog.accept();
  });
  const auto deep_choice = patchy::ui::run_pdf_options_dialog(nullptr, context);
  CHECK(saw && deep_choice.has_value() && !deep_choice->options.photoshop_layers);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("saveOptions/pdfKeepLayersForReopening")).toBool());
}

// Images (832 follow-up): Compression, Quality and Downsampling in one form with their combos
// lined up (Preset moved above Pages in follow-up 2); Quality only for the lossy codecs; JPEG 2000 says it is for image pages
// when editable objects are on; the answer is stored so an older build reads JPEG at the level.
void ui_pdf_options_images_section_lines_up_compression_and_quality() {
  PdfOptionSettings restore;
  patchy::ui::app_settings().setValue(QStringLiteral("saveOptions/pdfPreset"), QStringLiteral("custom"));
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* group = child<QGroupBox>(dialog, "multiPagePdfImagesGroup");
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* compression = child<QComboBox>(dialog, "multiPagePdfCompressionCombo");
    auto* quality = child<QComboBox>(dialog, "multiPagePdfImageQualityCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    auto* note = child<QLabel>(dialog, "multiPagePdfJpeg2000Note");
    auto* editable = child<QCheckBox>(dialog, "multiPagePdfEditableCheck");
    if (group == nullptr || preset == nullptr || compression == nullptr || quality == nullptr ||
        downsample == nullptr || note == nullptr || editable == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(group->title() == QStringLiteral("Images"));
    CHECK(!group->isAncestorOf(preset));
    const QList<QComboBox*> combos{compression, quality, downsample};
    for (auto* combo : combos) {
      CHECK(group->isAncestorOf(combo));
      // One column: every combo starts where the first one does.
      CHECK(combo->mapTo(&dialog, QPoint(0, 0)).x() == compression->mapTo(&dialog, QPoint(0, 0)).x());
    }
    auto* form = group->findChild<QFormLayout*>();
    CHECK(form != nullptr && form->rowCount() == 3);
    if (form != nullptr) {
      auto* label = qobject_cast<QLabel*>(form->labelForField(downsample));
      CHECK(label != nullptr && label->text() == QStringLiteral("Downsampling:"));
    }
    CHECK(compression->count() == 3);
    CHECK(compression->itemData(0).toString() == QStringLiteral("zip"));
    CHECK(compression->itemData(2).toString() == QStringLiteral("jpeg2000"));
    CHECK(compression->itemText(2) == QStringLiteral("JPEG 2000"));
    CHECK(quality->count() == 3);
    CHECK(compression->isEnabled() && quality->isEnabled());
    compression->setCurrentIndex(compression->findData(QStringLiteral("zip")));
    QApplication::processEvents();
    CHECK(!quality->isEnabled());
    editable->setChecked(true);
    compression->setCurrentIndex(compression->findData(QStringLiteral("jpeg2000")));
    QApplication::processEvents();
    CHECK(quality->isEnabled());
    CHECK(note->isVisible() && note->text().contains(QStringLiteral("JPEG 2000")));
    editable->setChecked(false);
    QApplication::processEvents();
    CHECK(!note->isVisible());
    editable->setChecked(true);
    quality->setCurrentIndex(quality->findData(QStringLiteral("low")));
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("ui_pdf_options_832_images_section", dialog);
    // A named preset is JPEG at its level.
    preset->setCurrentIndex(preset->findData(QStringLiteral("smallest")));
    QApplication::processEvents();
    CHECK(compression->currentData().toString() == QStringLiteral("jpeg"));
    CHECK(!note->isVisible());
    preset->setCurrentIndex(preset->findData(QStringLiteral("custom")));
    compression->setCurrentIndex(compression->findData(QStringLiteral("jpeg2000")));
    quality->setCurrentIndex(quality->findData(QStringLiteral("low")));
    QApplication::processEvents();
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw && choice.has_value());
  if (choice.has_value()) {
    CHECK(!choice->options.lossless && choice->options.jpeg2000 && choice->options.jpeg_quality == 50);
    patchy::ui::ImageSaveOptions save_options;
    patchy::ui::apply_pdf_choice_to_save_options(*choice, save_options);
    CHECK(save_options.pdf_jpeg2000 && !save_options.pdf_lossless);
  }
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString() == QStringLiteral("low"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageCompression")).toString() == QStringLiteral("jpeg2000"));
  CHECK(patchy::ui::load_image_save_option_defaults().pdf_jpeg2000);
}

// The stored ids keep their meaning both ways: pdfImageQuality alone reads as before (lossless
// is ZIP, a level is JPEG at it), the compression key only adds JPEG 2000 to a level, and a
// "lossless" an older build wrote wins over it.
void ui_pdf_options_stored_compression_ids_keep_their_meaning() {
  PdfOptionSettings restore;
  auto settings = patchy::ui::app_settings();
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("jpeg"));
  CHECK(patchy::ui::stored_pdf_image_level_id() == QStringLiteral("high"));
  settings.setValue(QStringLiteral("saveOptions/pdfImageQuality"), QStringLiteral("lossless"));
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("zip"));
  CHECK(patchy::ui::stored_pdf_image_level_id() == QStringLiteral("high"));
  settings.setValue(QStringLiteral("saveOptions/pdfImageCompression"), QStringLiteral("jpeg2000"));
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("zip"));
  settings.setValue(QStringLiteral("saveOptions/pdfImageQuality"), QStringLiteral("medium"));
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("jpeg2000"));
  CHECK(patchy::ui::stored_pdf_image_level_id() == QStringLiteral("medium"));
  settings.setValue(QStringLiteral("saveOptions/pdfImageCompression"), QStringLiteral("nonsense"));
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("jpeg"));

  patchy::ui::store_pdf_image_compression(QStringLiteral("jpeg2000"), QStringLiteral("low"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString() == QStringLiteral("low"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageCompression")).toString() == QStringLiteral("jpeg2000"));
  // What a build without the choice does with these: JPEG at the same level.
  patchy::ui::PdfExportOptions older;
  CHECK(patchy::ui::apply_pdf_image_quality(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString(),
                                            older));
  CHECK(!older.lossless && older.jpeg_quality == 50 && !older.jpeg2000);
  patchy::ui::store_pdf_image_compression(QStringLiteral("zip"), QStringLiteral("medium"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString() == QStringLiteral("lossless"));
  CHECK(!settings.contains(QStringLiteral("saveOptions/pdfImageCompression")));
  patchy::ui::store_pdf_image_compression(QStringLiteral("jpeg"), QStringLiteral("medium"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString() == QStringLiteral("medium"));
  CHECK(!settings.contains(QStringLiteral("saveOptions/pdfImageCompression")));
  patchy::ui::store_pdf_image_compression(QStringLiteral("gif"), QStringLiteral("high"));  // ignored
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString() == QStringLiteral("medium"));

  patchy::ui::PdfExportOptions options;
  CHECK(patchy::ui::apply_pdf_image_compression(QStringLiteral("jpeg2000"), QStringLiteral("high"), options));
  CHECK(!options.lossless && options.jpeg2000 && options.jpeg_quality == 90);
  CHECK(patchy::ui::pdf_image_compression_id(options) == QStringLiteral("jpeg2000"));
  CHECK(patchy::ui::pdf_image_level_id(options) == QStringLiteral("high"));
  CHECK(!patchy::ui::apply_pdf_image_compression(QStringLiteral("jpeg"), QStringLiteral("lossless"), options));
  // The quality ids scripts and the book dialogs use mean JPEG.
  CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("medium"), options));
  CHECK(!options.jpeg2000);
  CHECK(patchy::ui::apply_pdf_image_compression(QStringLiteral("zip"), QString(), options));
  CHECK(options.lossless && patchy::ui::pdf_image_compression_id(options) == QStringLiteral("zip"));
  // A named preset is JPEG whatever Custom holds.
  settings.setValue(QStringLiteral("saveOptions/pdfPreset"), QStringLiteral("standard"));
  patchy::ui::store_pdf_image_compression(QStringLiteral("jpeg2000"), QStringLiteral("high"));
  CHECK(!patchy::ui::load_image_save_option_defaults().pdf_jpeg2000);
}

// The missing-font line (831 follow-up): it names the count beside the button, hides without
// missing fonts, and the button's answer updates it.
void ui_pdf_options_missing_font_line_offers_resolve_before_saving() {
  PdfOptionSettings restore;
  auto context = save_as_context();
  context.missing_font_count = 2;
  int calls = 0;
  context.resolve_missing_fonts = [&calls] {
    ++calls;
    return calls == 1 ? 1 : 0;
  };
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* row = child<QWidget>(dialog, "multiPagePdfMissingFontsRow");
    auto* count = child<QLabel>(dialog, "multiPagePdfMissingFontsCountLabel");
    auto* button = child<QPushButton>(dialog, "multiPagePdfResolveMissingFontsButton");
    auto* check = child<QCheckBox>(dialog, "multiPagePdfMissingFontsCheck");
    if (row == nullptr || count == nullptr || button == nullptr || check == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(row->isVisible() && button->isVisible());
    CHECK(count->text().startsWith(QStringLiteral("This document uses 2 missing font")));
    // Under the check box, starting where its text does.
    CHECK(row->mapTo(&dialog, QPoint(0, 0)).y() > check->mapTo(&dialog, QPoint(0, 0)).y());
    CHECK(count->mapTo(&dialog, QPoint(0, 0)).x() > check->mapTo(&dialog, QPoint(0, 0)).x());
    CHECK(!button->autoDefault());
    button->click();
    QApplication::processEvents();
    CHECK(count->text().startsWith(QStringLiteral("This document uses 1 missing font")));
    button->click();
    QApplication::processEvents();
    CHECK(!row->isVisible() && !check->isVisible());
    saw = true;
    dialog.accept();
  });
  CHECK(patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
  CHECK(saw && calls == 2);

  // Nothing missing: no line and no check box (issue 832, follow-up 3).
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* row = child<QWidget>(dialog, "multiPagePdfMissingFontsRow");
    auto* check = child<QCheckBox>(dialog, "multiPagePdfMissingFontsCheck");
    CHECK(row != nullptr && !row->isVisible());
    CHECK(check != nullptr && !check->isVisible());
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, save_as_context()).has_value());
  CHECK(saw);
}

// Through Save As on a document with text in two missing fonts: the line counts them and its
// button opens Type > Resolve Missing Fonts over PDF Options.
void ui_save_as_pdf_offers_resolve_missing_fonts() {
  PdfOptionSettings restore;
  SettingsValueRestorer layer_policy(QStringLiteral("saveOptions/pdfLayerPolicy"));
  patchy::ui::app_settings().remove(QStringLiteral("saveOptions/pdfLayerPolicy"));
  QTemporaryDir temp;
  CHECK(temp.isValid());
  patchy::Document document(320, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const QString families[] = {QStringLiteral("PatchyDefinitelyMissingFont123456"),
                              QStringLiteral("PatchyAnotherMissingFace98765")};
  for (int index = 0; index < 2; ++index) {
    auto pixels = solid_pixels(160, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
    fill_pixel_rect(pixels, QRect(0, 0, 140, 30), QColor(20, 20, 20, 255));
    const std::string name = index == 0 ? "Title" : "Caption";
    patchy::Layer layer(document.allocate_layer_id(), name, std::move(pixels));
    layer.set_bounds(patchy::Rect{40, 40 + index * 70, 160, 36});
    layer.metadata()[patchy::kLayerMetadataText] = name;
    layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
    layer.metadata()[patchy::kLayerMetadataTextFont] = families[index].toStdString();
    layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
    layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
    layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
    document.add_layer(std::move(layer));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Fonts"));
  QApplication::processEvents();
  auto seen = std::make_shared<bool>(false);
  auto opened = std::make_shared<bool>(false);
  accept_save_file_dialog_then(QStringLiteral("saveAsFileDialog"), temp.filePath(QStringLiteral("fonts.pdf")),
                               [seen, opened] {
    auto* dialog = find_top_level_dialog(QStringLiteral("multiPagePdfExportDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* row = dialog->findChild<QWidget*>(QStringLiteral("multiPagePdfMissingFontsRow"));
    auto* count = dialog->findChild<QLabel*>(QStringLiteral("multiPagePdfMissingFontsCountLabel"));
    auto* button = dialog->findChild<QPushButton*>(QStringLiteral("multiPagePdfResolveMissingFontsButton"));
    auto* editable = dialog->findChild<QCheckBox*>(QStringLiteral("multiPagePdfEditableCheck"));
    CHECK(row != nullptr && count != nullptr && button != nullptr && editable != nullptr);
    if (row == nullptr || count == nullptr || button == nullptr || editable == nullptr) {
      dialog->reject();
      return;
    }
    editable->setChecked(true);
    QApplication::processEvents();
    CHECK(row->isVisible());
    CHECK(count->text().contains(QStringLiteral("2")));
    patchy::test::ui::save_widget_artifact("ui_pdf_options_831_missing_fonts", *dialog);
    when_dialog_visible(QStringLiteral("missingFontsDialog"), [opened](QDialog& fonts) {
      *opened = true;
      fonts.reject();
    });
    button->click();
    QApplication::processEvents();
    // Cancelled: both are still missing.
    CHECK(row->isVisible() && count->text().contains(QStringLiteral("2")));
    *seen = true;
    dialog->reject();
  });
  require_action(window, "fileSaveAsAction")->trigger();
  QApplication::processEvents();
  CHECK(*seen && *opened);
  CHECK(!QFile::exists(temp.filePath(QStringLiteral("fonts.pdf"))));
}

patchy::Document page_document(int width, int height, double ppi, bool two_layers) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = ppi;
  document.print_settings().vertical_ppi = ppi;
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto* pixel = pixels.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(x % 256);
      pixel[1] = static_cast<std::uint8_t>(y % 256);
      pixel[2] = static_cast<std::uint8_t>((x + y) % 256);
      pixel[3] = 255;
    }
  }
  document.add_pixel_layer("Photo", std::move(pixels));
  if (two_layers) {
    // Layers are canvas-sized; the overlay covers its top-left quarter.
    patchy::PixelBuffer top(width, height, patchy::PixelFormat::rgba8());
    top.clear(0);
    for (int y = 0; y < height / 2; ++y) {
      for (int x = 0; x < width / 2; ++x) {
        auto* pixel = top.pixel(x, y);
        pixel[0] = 250;
        pixel[1] = 40;
        pixel[2] = static_cast<std::uint8_t>(x % 256);
        pixel[3] = 160;
      }
    }
    auto& layer = document.add_pixel_layer("Overlay", std::move(top));
    layer.set_blend_mode(patchy::BlendMode::Multiply);
  }
  return document;
}

std::vector<std::uint8_t> read_bytes(const QString& path) {
  QFile file(path);
  CHECK(file.open(QIODevice::ReadOnly));
  const auto data = file.readAll();
  return {data.begin(), data.end()};
}

// The widest image the file's pages draw.
std::int64_t widest_image(const std::vector<std::uint8_t>& bytes, std::string_view password = {}) {
  const auto file = patchy::pdf::File::open(bytes, nullptr, password);
  CHECK(file.has_value() && file->decryption_ok());
  std::int64_t widest = 0;
  if (!file.has_value()) {
    return widest;
  }
  for (const auto number : file->object_numbers()) {
    const auto& object = file->object(patchy::pdf::Reference{number, 0});
    if (object.stream() != nullptr && file->get(object, "Subtype").name() == "Image") {
      widest = std::max(widest, file->get(object, "Width").integer(0));
    }
  }
  return widest;
}

// Downsampling reduces an image above the target on image pages and on Qt-engine pages, and
// never enlarges one below it.
void ui_pdf_export_downsamples_above_the_target_only() {
  ensure_artifact_dir();
  const auto path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/pdf_downsample.pdf"));
  // 600 x 300 at 600 ppi: one inch by half an inch.
  const auto document = page_document(600, 300, 600.0, false);
  patchy::ui::PdfExportOptions options;
  options.lossless = false;
  options.pages = patchy::ui::PdfPageSource::Canvas;
  patchy::ui::write_pdf_document_file(document, path, options);
  CHECK(widest_image(read_bytes(path)) == 600);
  options.downsample_ppi = 300;
  patchy::ui::write_pdf_document_file(document, path, options);
  CHECK(widest_image(read_bytes(path)) == 300);
  // At or below the target nothing changes.
  options.downsample_ppi = 600;
  patchy::ui::write_pdf_document_file(document, path, options);
  CHECK(widest_image(read_bytes(path)) == 600);
  const auto low = page_document(144, 72, 72.0, false);
  options.downsample_ppi = 150;
  patchy::ui::write_pdf_document_file(low, path, options);
  CHECK(widest_image(read_bytes(path)) == 144);
  CHECK(patchy::ui::pdf_detail::downsampled_size(600, 300, 600.0, 150) == QSize(150, 75));
  CHECK(patchy::ui::pdf_detail::downsampled_size(600, 300, 300.3, 300) == QSize(600, 300));
  CHECK(patchy::ui::pdf_detail::downsampled_size(600, 300, 600.0, 0) == QSize(600, 300));

  // Through Qt's engine (a second layer keeps the page from being one image).
  const auto layered = page_document(600, 300, 600.0, true);
  options.editable_layers = true;
  options.downsample_ppi = 0;
  patchy::ui::write_pdf_document_file(layered, path, options);
  const auto full = widest_image(read_bytes(path));
  CHECK(full >= 300);
  options.downsample_ppi = 150;
  patchy::ui::write_pdf_document_file(layered, path, options);
  const auto reduced = widest_image(read_bytes(path));
  CHECK(reduced > 0 && reduced <= 151);
  CHECK(reduced < full);
}

// The layers and the password through the app's writer, to a Unicode path: Patchy's reader
// gives back the layers, and the encrypted file opens only with its password, from the
// image writer and from Qt's engine alike. A short name: the finishing pass writes the file
// to a temporary whose writer makes its own temporary beside it, so this path carries two
// temporaries' growth, and the combined stem would pass kLongestTestRelativePath
// (docs/testing.md, "Working folder depth"); ui_pdf_export_writes_unicode_paths saves under
// every name class.
void ui_pdf_export_keeps_layers_and_password_to_a_unicode_path() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"pdf-finish");
  const auto path =
      patchy::ui::to_qstring(dir / patchy::test::unicode_path_piece(u8"せす café \U0001F3A8.pdf"));
  const auto document = page_document(80, 60, 72.0, true);
  patchy::ui::PdfExportOptions options;
  options.pages = patchy::ui::PdfPageSource::Canvas;
  options.photoshop_layers = true;
  std::vector<std::string> notices;
  patchy::ui::write_pdf_document_file(document, path, options, &notices);
  CHECK(notices.empty());
  const auto bytes = read_bytes(path);
  CHECK(patchy::pdf::has_photoshop_layers(bytes));
  const auto reopened = patchy::pdf::read_photoshop_layers_file(patchy::ui::to_filesystem_path(path));
  CHECK(reopened.layers().size() == 2U);
  if (reopened.layers().size() == 2U) {
    CHECK(reopened.layers()[0].name() == "Photo");
    CHECK(reopened.layers()[1].name() == "Overlay");
    CHECK(reopened.layers()[1].blend_mode() == patchy::BlendMode::Multiply);
  }
  // No temporary is left beside it.
  std::size_t files = 0;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    static_cast<void>(entry);
    ++files;
  }
  CHECK(files == 1U);

  for (const bool editable : {false, true}) {
    options.editable_layers = editable;
    options.open_password = QStringLiteral("päss");
    patchy::ui::write_pdf_document_file(document, path, options);
    const auto encrypted = read_bytes(path);
    const auto opened = patchy::pdf::File::open(encrypted, nullptr, "p\xC3\xA4ss");
    CHECK(opened.has_value() && opened->is_encrypted() && opened->decryption_ok());
    const auto refused = patchy::pdf::File::open(encrypted, nullptr, "pass");
    CHECK(refused.has_value() && !refused->decryption_ok());
    if (opened.has_value() && opened->decryption_ok()) {
      CHECK(opened->pages().size() == 1U);
      CHECK(!opened->get(opened->pages().front().dict, "PieceInfo").is_null());
    }
    // Kept for checks in other PDF readers (password "p\u00E4ss").
    ensure_artifact_dir();
    const auto copy = QDir::current().absoluteFilePath(editable ? QStringLiteral("test-artifacts/pdf_password_qt_engine.pdf")
                                                                : QStringLiteral("test-artifacts/pdf_password_image_page.pdf"));
    QFile::remove(copy);
    CHECK(QFile::copy(path, copy));
  }

  // Several pages keep no layers, and say so.
  notices.clear();
  options.open_password.clear();
  options.editable_layers = false;
  const patchy::Document* pages[] = {&document, &document};
  CHECK(patchy::ui::write_multipage_pdf_file(pages, path, options, &notices));
  CHECK(!notices.empty() && notices.front().find("one page") != std::string::npos);
  CHECK(!patchy::pdf::has_photoshop_layers(read_bytes(path)));
}

// Through Save As: PDF Options' answer reaches the writer, with the layers kept and the
// password set, and the password is in no setting afterwards.
void ui_save_as_pdf_keeps_layers_and_password() {
  PdfOptionSettings restore;
  QTemporaryDir temp;
  CHECK(temp.isValid());
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(page_document(120, 80, 72.0, true), QStringLiteral("Layers"));
  QApplication::processEvents();
  for (const bool with_password : {false, true}) {
    const auto path = temp.filePath(with_password ? QStringLiteral("locked.pdf") : QStringLiteral("layers.pdf"));
    auto seen = std::make_shared<bool>(false);
    accept_save_file_dialog_then(QStringLiteral("saveAsFileDialog"), path, [seen, with_password] {
      auto* dialog = find_top_level_dialog(QStringLiteral("multiPagePdfExportDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* canvas = dialog->findChild<QRadioButton*>(QStringLiteral("multiPagePdfCanvasRadio"));
      auto* editable = dialog->findChild<QCheckBox*>(QStringLiteral("multiPagePdfEditableCheck"));
      auto* reopen = dialog->findChild<QCheckBox*>(QStringLiteral("multiPagePdfReopenLayersCheck"));
      auto* password_check = dialog->findChild<QCheckBox*>(QStringLiteral("multiPagePdfPasswordCheck"));
      auto* password = dialog->findChild<QLineEdit*>(QStringLiteral("multiPagePdfPasswordEdit"));
      auto* confirm = dialog->findChild<QLineEdit*>(QStringLiteral("multiPagePdfPasswordConfirmEdit"));
      auto* save = dialog->findChild<QPushButton*>(QStringLiteral("multiPagePdfExportButton"));
      if (canvas == nullptr || editable == nullptr || reopen == nullptr || password_check == nullptr ||
          password == nullptr || confirm == nullptr || save == nullptr) {
        CHECK(false);
        dialog->reject();
        return;
      }
      canvas->setChecked(true);
      editable->setChecked(false);
      reopen->setChecked(true);
      // The password fields always start empty.
      CHECK(!password_check->isChecked() && password->text().isEmpty());
      if (with_password) {
        password_check->setChecked(true);
        password->setText(QStringLiteral("letmein"));
        confirm->setText(QStringLiteral("letmein"));
      }
      QApplication::processEvents();
      CHECK(save->isEnabled());
      *seen = true;
      save->click();
    });
    require_action(window, "fileSaveAsAction")->trigger();
    QApplication::processEvents();
    CHECK(*seen);
    const auto bytes = read_bytes(path);
    if (!with_password) {
      CHECK(patchy::pdf::has_photoshop_layers(bytes));
      const auto reopened = patchy::pdf::read_photoshop_layers(bytes);
      CHECK(reopened.layers().size() == 2U);
      continue;
    }
    const auto opened = patchy::pdf::File::open(bytes, nullptr, "letmein");
    CHECK(opened.has_value() && opened->is_encrypted() && opened->decryption_ok());
    if (opened.has_value() && opened->decryption_ok()) {
      CHECK(!opened->get(opened->pages().front().dict, "PieceInfo").is_null());
    }
    const auto refused = patchy::pdf::File::open(bytes, nullptr, "");
    CHECK(refused.has_value() && !refused->decryption_ok());
  }
  auto settings = patchy::ui::app_settings();
  for (const auto& key : settings.allKeys()) {
    CHECK(!settings.value(key).toString().contains(QStringLiteral("letmein")));
  }
}

// A photo-like page: smooth gradients under seeded noise.
patchy::Document photo_document(int width, int height, bool transparent_corner) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  std::uint64_t state = 0x832ULL;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      state = state * 6364136223846793005ULL + 1442695040888963407ULL;
      const int grain = static_cast<int>(state >> 61U) - 4;
      auto* pixel = pixels.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(std::clamp(60 + x * 150 / width + grain, 0, 255));
      pixel[1] = static_cast<std::uint8_t>(std::clamp(90 + y * 120 / height + grain, 0, 255));
      pixel[2] = static_cast<std::uint8_t>(std::clamp(200 - (x + y) * 100 / (width + height) + grain, 0, 255));
      pixel[3] = transparent_corner && x < width / 4 && y < height / 4 ? 0 : 255;
    }
  }
  document.add_pixel_layer("Photo", std::move(pixels));
  return document;
}

bool contains_text(const std::vector<std::uint8_t>& bytes, std::string_view text) {
  return std::search(bytes.begin(), bytes.end(), text.begin(), text.end()) != bytes.end();
}

// JPEG 2000 image pages (832 follow-up): /JPXDecode streams, the same bytes every run, no
// larger than JPEG at the same quality, a soft mask for transparency, and Patchy's PDF import
// opens the page as one image close to the canvas.
void ui_pdf_export_jpeg2000_pages_are_deterministic_and_reopen() {
  ensure_artifact_dir();
  const auto jpx_path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/pdf_jpeg2000_page.pdf"));
  const auto jpeg_path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/pdf_jpeg_page.pdf"));
  const auto document = photo_document(480, 320, false);
  for (const char* level : {"high", "medium", "low"}) {
    patchy::ui::PdfExportOptions options;
    options.pages = patchy::ui::PdfPageSource::Canvas;
    CHECK(patchy::ui::apply_pdf_image_compression(QStringLiteral("jpeg"), QLatin1String(level), options));
    patchy::ui::write_pdf_document_file(document, jpeg_path, options);
    CHECK(patchy::ui::apply_pdf_image_compression(QStringLiteral("jpeg2000"), QLatin1String(level), options));
    patchy::ui::write_pdf_document_file(document, jpx_path, options);
    const auto jpeg = read_bytes(jpeg_path);
    const auto jpx = read_bytes(jpx_path);
    CHECK(contains_text(jpx, "/JPXDecode") && !contains_text(jpx, "/DCTDecode"));
    CHECK(jpx.size() <= jpeg.size());
    std::printf("  %s: JPEG %zu bytes, JPEG 2000 %zu bytes\n", level, jpeg.size(), jpx.size());
    patchy::ui::write_pdf_document_file(document, jpx_path, options);
    CHECK(read_bytes(jpx_path) == jpx);
  }
  // Transparency rides a Flate soft mask beside the JPX image.
  const auto transparent = photo_document(160, 120, true);
  patchy::ui::PdfExportOptions options;
  options.pages = patchy::ui::PdfPageSource::Canvas;
  CHECK(patchy::ui::apply_pdf_image_compression(QStringLiteral("jpeg2000"), QStringLiteral("high"), options));
  const auto masked_path = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/pdf_jpeg2000_masked.pdf"));
  patchy::ui::write_pdf_document_file(transparent, masked_path, options);
  const auto masked = read_bytes(masked_path);
  CHECK(contains_text(masked, "/JPXDecode") && contains_text(masked, "/SMask"));

  // Patchy's reader takes the opaque page as one JPX image an export can carry over.
  CHECK(patchy::ui::apply_pdf_image_compression(QStringLiteral("jpeg2000"), QStringLiteral("high"), options));
  patchy::ui::write_pdf_document_file(document, jpx_path, options);
  const patchy::pdf::PageReader reader(read_bytes(jpx_path));
  const auto probe = reader.probe_page(0);
  CHECK(probe.source_page != nullptr && probe.source_page->filter == "JPXDecode");
#if defined(PATCHY_HAVE_QT_PDF)
  patchy::ui::PdfImportOptions import_options;
  import_options.pages = {0};
  import_options.resolution_ppi = 72;
  QString error;
  const auto reopened = patchy::ui::load_pdf_document(jpx_path, import_options, QString(), &error);
  CHECK(reopened.has_value());
  if (reopened.has_value()) {
    const auto& back = std::as_const(reopened->document);
    CHECK(back.width() == document.width() && back.height() == document.height());
    if (back.width() == document.width() && back.height() == document.height() && !back.layers().empty()) {
      const auto& original = std::as_const(document).layers().front().pixels();
      const auto& pixels = back.layers().front().pixels();
      double squared = 0.0;
      for (int y = 0; y < back.height(); ++y) {
        for (int x = 0; x < back.width(); ++x) {
          for (int c = 0; c < 3; ++c) {
            const double d = static_cast<double>(pixels.pixel(x, y)[c]) - original.pixel(x, y)[c];
            squared += d * d;
          }
        }
      }
      const double mse = squared / (3.0 * back.width() * back.height());
      const double psnr = mse > 0.0 ? 10.0 * std::log10(255.0 * 255.0 / mse) : 99.0;
      std::printf("  reopened JPEG 2000 page: %.2f dB\n", psnr);
      CHECK(psnr > 32.0);
    }
  }
#endif
}

// The line under the body says only what keeps Save off, and takes no room otherwise: no page
// count (the page choices name theirs), shown with each of the three blocking messages
// (GitHub issue 831, follow-up 3).
void ui_pdf_options_summary_shows_only_what_keeps_save_off() {
  PdfOptionSettings restore;
  auto context = save_as_context();
  context.documents = {{QStringLiteral("One"), 1}, {QStringLiteral("Two"), 2}};
  context.active_session_id = 1;
  context.default_source = patchy::ui::MultiPagePdfSource::OpenDocuments;
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* summary = child<QLabel>(dialog, "multiPagePdfSummaryLabel");
    auto* save = child<QPushButton>(dialog, "multiPagePdfExportButton");
    auto* list = child<QListWidget>(dialog, "multiPagePdfDocumentsList");
    auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
    auto* password_check = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
    auto* password = child<QLineEdit>(dialog, "multiPagePdfPasswordEdit");
    auto* confirm = child<QLineEdit>(dialog, "multiPagePdfPasswordConfirmEdit");
    if (summary == nullptr || save == nullptr || list == nullptr || canvas == nullptr || password_check == nullptr ||
        password == nullptr || confirm == nullptr) {
      dialog.reject();
      return;
    }
    QApplication::processEvents();
    const auto hidden_with_save_on = [&] {
      CHECK(save->isEnabled());
      CHECK(!summary->isVisibleTo(&dialog));
    };
    const auto shown_with_save_off = [&](const QString& words) {
      CHECK(!save->isEnabled());
      CHECK(summary->isVisible() && summary->text().contains(words));
    };
    hidden_with_save_on();
    for (const auto* label : dialog.findChildren<QLabel*>()) {
      CHECK(!label->text().contains(QStringLiteral("will be written")));
    }
    list->clearSelection();
    QApplication::processEvents();
    shown_with_save_off(QStringLiteral("Select at least one document"));
    list->item(0)->setSelected(true);
    QApplication::processEvents();
    hidden_with_save_on();
    canvas->setChecked(true);
    password_check->setChecked(true);
    QApplication::processEvents();
    shown_with_save_off(QStringLiteral("Enter the password"));
    password->setText(QStringLiteral("abc"));
    QApplication::processEvents();
    shown_with_save_off(QStringLiteral("not the same"));
    confirm->setText(QStringLiteral("abc"));
    QApplication::processEvents();
    hidden_with_save_on();
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
  CHECK(saw);
}

// With "Include hidden groups" unticked the groups choice counts only the visible groups, so it
// always names the pages written (GitHub issue 831, follow-up 3).
void ui_pdf_options_group_count_follows_hidden_groups() {
  PdfOptionSettings restore;
  SettingsValueRestorer hidden_key(QStringLiteral("exportOptions/multiPagePdfHiddenGroups"));
  patchy::ui::app_settings().setValue(QStringLiteral("exportOptions/multiPagePdfHiddenGroups"), true);
  auto context = save_as_context();
  context.top_level_group_count = 3;
  context.hidden_group_count = 1;
  context.default_source = patchy::ui::MultiPagePdfSource::TopLevelGroups;
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* groups = child<QRadioButton>(dialog, "multiPagePdfGroupsRadio");
    auto* hidden = child<QCheckBox>(dialog, "multiPagePdfHiddenGroupsCheck");
    if (groups == nullptr || hidden == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(groups->isChecked() && hidden->isChecked());
    CHECK(groups->text().contains(QStringLiteral("(3 ")) && !groups->text().contains(QStringLiteral("(2 ")));
    hidden->setChecked(false);
    QApplication::processEvents();
    CHECK(groups->text().contains(QStringLiteral("(2 ")) && !groups->text().contains(QStringLiteral("(3 ")));
    hidden->setChecked(true);
    QApplication::processEvents();
    CHECK(groups->text().contains(QStringLiteral("(3 ")));
    hidden->setChecked(false);
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, context);
  CHECK(saw && choice.has_value());
  if (choice.has_value()) {
    CHECK(choice->source == patchy::ui::MultiPagePdfSource::TopLevelGroups);
    CHECK(!choice->include_hidden_groups);
  }
}

// Where a radio button's text starts in its style, measured left to right.
int radio_text_offset(const QRadioButton& radio) {
  QStyleOptionButton option;
  option.initFrom(&radio);
  option.direction = Qt::LeftToRight;
  option.rect = QRect(0, 0, 400, 40);
  const int contents = radio.style()->subElementRect(QStyle::SE_RadioButtonContents, &option, &radio).left();
  return contents > 0 ? contents
                      : radio.style()->pixelMetric(QStyle::PM_ExclusiveIndicatorWidth, &option, &radio) +
                            radio.style()->pixelMetric(QStyle::PM_RadioButtonLabelSpacing, &option, &radio);
}

// "Draw ungrouped layers on every page" and "Include hidden groups" start where the groups
// choice's text does, on the mirrored side in a right-to-left language (GitHub issue 831,
// follow-up 3).
void ui_pdf_options_group_options_are_indented_under_their_choice() {
  PdfOptionSettings restore;
  const auto direction = QApplication::layoutDirection();
  for (const bool right_to_left : {false, true}) {
    QApplication::setLayoutDirection(right_to_left ? Qt::RightToLeft : Qt::LeftToRight);
    auto context = save_as_context();
    context.hidden_group_count = 1;
    context.default_source = patchy::ui::MultiPagePdfSource::TopLevelGroups;
    bool saw = false;
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw, right_to_left](QDialog& dialog) {
      auto* pages = child<QGroupBox>(dialog, "multiPagePdfPagesGroup");
      auto* groups = child<QRadioButton>(dialog, "multiPagePdfGroupsRadio");
      auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
      auto* ungrouped = child<QCheckBox>(dialog, "multiPagePdfUngroupedCheck");
      auto* hidden = child<QCheckBox>(dialog, "multiPagePdfHiddenGroupsCheck");
      if (pages == nullptr || groups == nullptr || canvas == nullptr || ungrouped == nullptr || hidden == nullptr) {
        dialog.reject();
        return;
      }
      QApplication::processEvents();
      CHECK(dialog.isRightToLeft() == right_to_left);
      const int indent = radio_text_offset(*groups);
      CHECK(indent > 0);
      const QRect radio(groups->mapTo(pages, QPoint(0, 0)), groups->size());
      for (auto* box : {ungrouped, hidden}) {
        CHECK(box->isVisible() && box->isEnabled());
        const QRect rect(box->mapTo(pages, QPoint(0, 0)), box->size());
        if (right_to_left) {
          CHECK(radio.right() - rect.right() == indent);
          CHECK(rect.left() == radio.left());
        } else {
          CHECK(rect.left() - radio.left() == indent);
          CHECK(rect.right() == radio.right());
        }
      }
      // The other choices stay where they were, level with the groups choice.
      CHECK(canvas->mapTo(pages, QPoint(0, 0)).x() == radio.left());
      save_whole_pdf_options(right_to_left ? "ui_pdf_options_831_fu3_groups_rtl" : "ui_pdf_options_831_fu3_groups",
                             dialog);
      saw = true;
      dialog.reject();
    });
    CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
    CHECK(saw);
  }
  QApplication::setLayoutDirection(direction);
}

// Preset is the dialog's first row, above Pages and outside every section, with a line under
// it (GitHub issue 832, follow-up 2).
void ui_pdf_options_preset_sits_above_pages() {
  PdfOptionSettings restore;
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* body = child<QWidget>(dialog, "multiPagePdfBody");
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* separator = child<QFrame>(dialog, "multiPagePdfPresetSeparator");
    auto* pages = child<QGroupBox>(dialog, "multiPagePdfPagesGroup");
    if (body == nullptr || preset == nullptr || separator == nullptr || pages == nullptr) {
      dialog.reject();
      return;
    }
    QApplication::processEvents();
    for (auto* parent = preset->parentWidget(); parent != nullptr && parent != &dialog;
         parent = parent->parentWidget()) {
      CHECK(qobject_cast<QGroupBox*>(parent) == nullptr);
    }
    CHECK(separator->frameShape() == QFrame::HLine && separator->isVisible());
    const int preset_bottom = preset->mapTo(body, QPoint(0, preset->height())).y();
    const int separator_top = separator->mapTo(body, QPoint(0, 0)).y();
    const int pages_top = pages->mapTo(body, QPoint(0, 0)).y();
    CHECK(preset_bottom <= separator_top);
    CHECK(separator_top < pages_top);
    // Nothing of the body sits above the preset.
    for (auto* group : body->findChildren<QGroupBox*>()) {
      CHECK(group->mapTo(body, QPoint(0, 0)).y() > preset_bottom);
    }
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, save_as_context()).has_value());
  CHECK(saw);
}

// Smallest file size also leaves out the layers for reopening; the other presets leave that
// box alone, and no preset touches the editable objects, the missing-font choice or the
// password. Ticking it again under Smallest file size makes the preset Custom with the
// image values kept (GitHub issue 832, follow-up 2).
void ui_pdf_options_smallest_file_size_leaves_out_reopen_layers() {
  PdfOptionSettings restore;
  SettingsValueRestorer missing_key(QStringLiteral("saveOptions/pdfMissingFontsAsImages"));
  auto settings = patchy::ui::app_settings();
  settings.setValue(QStringLiteral("saveOptions/pdfKeepLayersForReopening"), true);
  settings.setValue(QStringLiteral("saveOptions/pdfMissingFontsAsImages"), true);
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* reopen = child<QCheckBox>(dialog, "multiPagePdfReopenLayersCheck");
    auto* editable = child<QCheckBox>(dialog, "multiPagePdfEditableCheck");
    auto* missing = child<QCheckBox>(dialog, "multiPagePdfMissingFontsCheck");
    auto* password_check = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
    auto* password = child<QLineEdit>(dialog, "multiPagePdfPasswordEdit");
    auto* confirm = child<QLineEdit>(dialog, "multiPagePdfPasswordConfirmEdit");
    auto* compression = child<QComboBox>(dialog, "multiPagePdfCompressionCombo");
    auto* quality = child<QComboBox>(dialog, "multiPagePdfImageQualityCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    if (preset == nullptr || reopen == nullptr || editable == nullptr || missing == nullptr ||
        password_check == nullptr || password == nullptr || confirm == nullptr || compression == nullptr ||
        quality == nullptr || downsample == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(preset->currentData().toString() == QStringLiteral("print"));
    CHECK(reopen->isEnabled() && reopen->isChecked());
    editable->setChecked(true);
    password_check->setChecked(true);
    password->setText(QStringLiteral("pw"));
    confirm->setText(QStringLiteral("pw"));
    const bool missing_before = missing->isChecked();
    CHECK(missing_before);
    preset->setCurrentIndex(preset->findData(QStringLiteral("standard")));
    QApplication::processEvents();
    CHECK(reopen->isChecked());
    preset->setCurrentIndex(preset->findData(QStringLiteral("smallest")));
    QApplication::processEvents();
    // The preset's own change is not an edit: it stays Smallest file size.
    CHECK(preset->currentData().toString() == QStringLiteral("smallest"));
    CHECK(!reopen->isChecked());
    CHECK(editable->isChecked() && missing->isChecked() == missing_before && password_check->isChecked());
    CHECK(password->text() == QStringLiteral("pw"));
    save_whole_pdf_options("ui_pdf_options_832_fu2_smallest", dialog);
    preset->setCurrentIndex(preset->findData(QStringLiteral("print")));
    QApplication::processEvents();
    CHECK(!reopen->isChecked());
    preset->setCurrentIndex(preset->findData(QStringLiteral("smallest")));
    QApplication::processEvents();
    reopen->setChecked(true);
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(compression->currentData().toString() == QStringLiteral("jpeg"));
    CHECK(quality->currentData().toString() == QStringLiteral("medium"));
    CHECK(downsample->currentData().toInt() == 150);
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw && choice.has_value());
  if (choice.has_value()) {
    CHECK(choice->options.photoshop_layers);
    CHECK(choice->options.downsample_ppi == 150 && choice->options.jpeg_quality == 75);
    CHECK(choice->options.open_password == QStringLiteral("pw"));
  }
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("custom"));
  CHECK(patchy::ui::stored_pdf_downsample_ppi() == 150);

  // A saved Smallest file size opens with the box unticked, whatever an older save left.
  settings.setValue(QStringLiteral("saveOptions/pdfPreset"), QStringLiteral("smallest"));
  settings.setValue(QStringLiteral("saveOptions/pdfKeepLayersForReopening"), true);
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* reopen = child<QCheckBox>(dialog, "multiPagePdfReopenLayersCheck");
    if (preset != nullptr && reopen != nullptr) {
      CHECK(preset->currentData().toString() == QStringLiteral("smallest"));
      CHECK(!reopen->isChecked());
    }
    saw = true;
    dialog.accept();
  });
  const auto smallest = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw && smallest.has_value() && !smallest->options.photoshop_layers);
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("smallest"));
  CHECK(!settings.value(QStringLiteral("saveOptions/pdfKeepLayersForReopening")).toBool());
}

// Compression, Quality and Downsampling stay editable under a named preset; a change that
// differs from it makes the preset Custom and keeps the edited values as Custom's; choosing a
// named preset applies its values again, and Custom brings back its own. Both a saved Custom
// and a saved named preset open as they were left (GitHub issue 832, follow-up 2).
void ui_pdf_options_editing_an_image_setting_switches_to_custom() {
  PdfOptionSettings restore;
  patchy::ui::app_settings().setValue(QStringLiteral("saveOptions/pdfPreset"), QStringLiteral("standard"));
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* compression = child<QComboBox>(dialog, "multiPagePdfCompressionCombo");
    auto* quality = child<QComboBox>(dialog, "multiPagePdfImageQualityCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    if (preset == nullptr || compression == nullptr || quality == nullptr || downsample == nullptr) {
      dialog.reject();
      return;
    }
    const auto values = [&] {
      return compression->currentData().toString() + QLatin1Char('/') + quality->currentData().toString() +
             QLatin1Char('/') + QString::number(downsample->currentData().toInt());
    };
    CHECK(preset->currentData().toString() == QStringLiteral("standard"));
    CHECK(compression->isEnabled() && quality->isEnabled() && downsample->isEnabled());
    CHECK(values() == QStringLiteral("jpeg/high/300"));
    quality->setCurrentIndex(quality->findData(QStringLiteral("low")));
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(values() == QStringLiteral("jpeg/low/300"));
    save_whole_pdf_options("ui_pdf_options_832_fu2_custom_after_edit", dialog);
    preset->setCurrentIndex(preset->findData(QStringLiteral("standard")));
    QApplication::processEvents();
    CHECK(values() == QStringLiteral("jpeg/high/300"));
    downsample->setCurrentIndex(downsample->findData(72));
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(values() == QStringLiteral("jpeg/high/72"));
    preset->setCurrentIndex(preset->findData(QStringLiteral("print")));
    QApplication::processEvents();
    CHECK(values() == QStringLiteral("jpeg/high/0"));
    compression->setCurrentIndex(compression->findData(QStringLiteral("jpeg2000")));
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(values() == QStringLiteral("jpeg2000/high/0"));
    preset->setCurrentIndex(preset->findData(QStringLiteral("smallest")));
    QApplication::processEvents();
    CHECK(values() == QStringLiteral("jpeg/medium/150"));
    // Custom comes back with the values last edited under it.
    preset->setCurrentIndex(preset->findData(QStringLiteral("custom")));
    QApplication::processEvents();
    CHECK(values() == QStringLiteral("jpeg2000/high/0"));
    // Under Custom an edit stays Custom.
    compression->setCurrentIndex(compression->findData(QStringLiteral("zip")));
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(!quality->isEnabled());
    saw = true;
    dialog.accept();
  });
  const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, save_as_context());
  CHECK(saw && choice.has_value());
  if (choice.has_value()) {
    CHECK(choice->options.lossless && choice->options.downsample_ppi == 0);
  }
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("custom"));
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("zip"));

  // The saved Custom opens as it was; a named preset chosen then is saved by its id and keeps
  // Custom's values for later.
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* compression = child<QComboBox>(dialog, "multiPagePdfCompressionCombo");
    if (preset == nullptr || compression == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(preset->currentData().toString() == QStringLiteral("custom"));
    CHECK(compression->currentData().toString() == QStringLiteral("zip"));
    preset->setCurrentIndex(preset->findData(QStringLiteral("standard")));
    QApplication::processEvents();
    CHECK(preset->currentData().toString() == QStringLiteral("standard"));
    saw = true;
    dialog.accept();
  });
  CHECK(patchy::ui::run_pdf_options_dialog(nullptr, save_as_context()).has_value() && saw);
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("standard"));
  CHECK(patchy::ui::stored_pdf_image_compression_id() == QStringLiteral("zip"));
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    auto* compression = child<QComboBox>(dialog, "multiPagePdfCompressionCombo");
    if (preset != nullptr && downsample != nullptr && compression != nullptr) {
      CHECK(preset->currentData().toString() == QStringLiteral("standard"));
      CHECK(compression->currentData().toString() == QStringLiteral("jpeg"));
      CHECK(downsample->currentData().toInt() == 300);
      preset->setCurrentIndex(preset->findData(QStringLiteral("custom")));
      QApplication::processEvents();
      CHECK(compression->currentData().toString() == QStringLiteral("zip"));
    }
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, save_as_context()).has_value() && saw);
}

// Keep layers for reopening shows for the whole canvas only. Another page choice hides it, box and
// note, without writing the layers or losing the answer (GitHub issue 832, follow-up 3).
void ui_pdf_options_reopen_layers_hide_without_the_whole_canvas() {
  PdfOptionSettings restore;
  auto settings = patchy::ui::app_settings();
  settings.setValue(QStringLiteral("saveOptions/pdfKeepLayersForReopening"), true);
  auto context = save_as_context();
  context.artboard_count = 2;
  context.documents = {{QStringLiteral("One"), 1}, {QStringLiteral("Two"), 2}};
  context.active_session_id = 1;
  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* reopen = child<QCheckBox>(dialog, "multiPagePdfReopenLayersCheck");
    auto* note = child<QLabel>(dialog, "multiPagePdfReopenLayersNote");
    auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
    if (reopen == nullptr || note == nullptr || canvas == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(reopen->isVisible() && reopen->isChecked() && note->isVisible());
    for (const auto* name :
         {"multiPagePdfDocumentsRadio", "multiPagePdfArtboardsRadio", "multiPagePdfGroupsRadio"}) {
      auto* other = child<QRadioButton>(dialog, name);
      canvas->setChecked(true);
      QApplication::processEvents();
      CHECK(reopen->isVisible() && reopen->isEnabled() && reopen->isChecked() && note->isVisible());
      if (other != nullptr) {
        other->setChecked(true);
      }
      QApplication::processEvents();
      CHECK(!reopen->isVisible() && !note->isVisible());
    }
    save_whole_pdf_options("ui_pdf_options_832_fu3_groups", dialog);
    saw = true;
    dialog.accept();
  });
  const auto groups = patchy::ui::run_pdf_options_dialog(nullptr, context);
  CHECK(saw && groups.has_value());
  if (groups.has_value()) {
    CHECK(groups->source == patchy::ui::MultiPagePdfSource::TopLevelGroups);
    CHECK(!groups->options.photoshop_layers);
  }
  CHECK(settings.value(QStringLiteral("saveOptions/pdfKeepLayersForReopening")).toBool());
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    saw = true;
    dialog.accept();
  });
  const auto canvas = patchy::ui::run_pdf_options_dialog(nullptr, context);
  CHECK(saw && canvas.has_value() && canvas->options.photoshop_layers);
}

// The document list and its buttons belong to One page per open document: hidden under the other
// choices, and starting where that choice's text does, on the mirrored side in a right-to-left
// language. Order and selection survive the hiding (GitHub issue 832, follow-up 3).
void ui_pdf_options_document_list_shows_under_its_choice_only() {
  PdfOptionSettings restore;
  const auto direction = QApplication::layoutDirection();
  for (const bool right_to_left : {false, true}) {
    QApplication::setLayoutDirection(right_to_left ? Qt::RightToLeft : Qt::LeftToRight);
    auto context = save_as_context();
    context.documents = {{QStringLiteral("One"), 1}, {QStringLiteral("Two"), 2}, {QStringLiteral("Three"), 3}};
    context.active_session_id = 1;
    bool saw = false;
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw, right_to_left](QDialog& dialog) {
      auto* pages = child<QGroupBox>(dialog, "multiPagePdfPagesGroup");
      auto* documents = child<QRadioButton>(dialog, "multiPagePdfDocumentsRadio");
      auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
      auto* list = child<QListWidget>(dialog, "multiPagePdfDocumentsList");
      auto* reverse = child<QPushButton>(dialog, "multiPagePdfReverseButton");
      if (pages == nullptr || documents == nullptr || canvas == nullptr || list == nullptr || reverse == nullptr) {
        dialog.reject();
        return;
      }
      const auto controls_visible = [&](bool visible) {
        CHECK(list->isVisibleTo(&dialog) == visible);
        for (const auto* name : {"multiPagePdfSelectAllButton", "multiPagePdfMoveUpButton", "multiPagePdfMoveDownButton",
                                 "multiPagePdfAutoSortButton", "multiPagePdfReverseButton"}) {
          auto* button = child<QPushButton>(dialog, name);
          CHECK(button != nullptr && button->isVisibleTo(&dialog) == visible);
        }
      };
      CHECK(canvas->isChecked() && documents->isVisible());
      controls_visible(false);
      if (!right_to_left) {
        save_whole_pdf_options("ui_pdf_options_832_fu3_export_canvas", dialog);
      }
      documents->setChecked(true);
      QApplication::processEvents();
      controls_visible(true);
      const int indent = radio_text_offset(*documents);
      const QRect radio(documents->mapTo(pages, QPoint(0, 0)), documents->size());
      const auto* row = list->parentWidget();
      const QRect rect(row->mapTo(pages, QPoint(0, 0)), row->size());
      CHECK(rect.top() > radio.top());
      CHECK(right_to_left ? radio.right() - rect.right() == indent : rect.left() - radio.left() == indent);
      reverse->click();
      list->item(0)->setSelected(false);
      save_whole_pdf_options(right_to_left ? "ui_pdf_options_832_fu3_documents_rtl" : "ui_pdf_options_832_fu3_documents",
                             dialog);
      canvas->setChecked(true);
      QApplication::processEvents();
      controls_visible(false);
      documents->setChecked(true);
      QApplication::processEvents();
      controls_visible(true);
      saw = true;
      dialog.accept();
    });
    const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, context);
    CHECK(saw && choice.has_value());
    if (choice.has_value()) {
      CHECK((choice->session_ids == std::vector<std::int64_t>{2, 1}));
    }
  }
  QApplication::setLayoutDirection(direction);
}

// One page per open document needs two documents: with only one open it stays, disabled and
// saying so, a remembered "documents" starts on the whole canvas and the document list stays
// hidden; with two it is enabled and names the count (GitHub issue 832, follow-up 5).
void ui_pdf_options_documents_choice_needs_two_documents() {
  PdfOptionSettings restore;
  const auto parent = make_themed_dialog_parent();
  for (const int open : {1, 2}) {
    auto context = save_as_context();
    context.title = QStringLiteral("Export Multi-Page PDF");
    context.accept_text = QStringLiteral("Export");
    context.default_source.reset();
    context.documents = {{QStringLiteral("One"), 1}};
    if (open == 2) {
      context.documents.push_back({QStringLiteral("Two"), 2});
    }
    context.active_session_id = 1;
    patchy::ui::app_settings().setValue(QStringLiteral("exportOptions/multiPagePdfSource"),
                                        QStringLiteral("documents"));
    bool saw = false;
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw, open](QDialog& dialog) {
      auto* documents = child<QRadioButton>(dialog, "multiPagePdfDocumentsRadio");
      auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
      auto* list = child<QListWidget>(dialog, "multiPagePdfDocumentsList");
      if (documents == nullptr || canvas == nullptr || list == nullptr) {
        dialog.reject();
        return;
      }
      CHECK(documents->isVisibleTo(&dialog));
      if (open == 1) {
        CHECK(!documents->isEnabled() && !documents->isChecked());
        CHECK(documents->text() == QStringLiteral("One page per open document (only one is open)"));
        CHECK(canvas->isChecked());
        CHECK(!list->isVisibleTo(&dialog));
        save_whole_pdf_options("ui_pdf_options_832_fu5_one_document", dialog);
      } else {
        CHECK(documents->isEnabled() && documents->isChecked());
        CHECK(documents->text() == QStringLiteral("One page per open document (2 document(s))"));
        CHECK(list->isVisibleTo(&dialog));
        save_whole_pdf_options("ui_pdf_options_832_fu5_two_documents", dialog);
      }
      saw = true;
      dialog.reject();
    });
    CHECK(!patchy::ui::run_pdf_options_dialog(parent.get(), context).has_value());
    CHECK(saw);
    // Cancel stores nothing: the remembered choice is still "documents".
    CHECK(patchy::ui::app_settings().value(QStringLiteral("exportOptions/multiPagePdfSource")).toString() ==
          QStringLiteral("documents"));
  }
}

// The missing-font rows of Export Multi-Page PDF follow the documents that will be written: one
// family counts once however many of them use it, the current document's count stands for the
// other page choices, and Resolve Missing Fonts, which works on the current document, hides while
// that document has nothing to resolve or is not written (GitHub issue 832, follow-up 3).
void ui_pdf_options_missing_fonts_follow_the_selected_documents() {
  PdfOptionSettings restore;
  auto context = save_as_context();
  context.documents = {{QStringLiteral("Plain"), 1}, {QStringLiteral("A"), 2}, {QStringLiteral("A and B"), 3}};
  context.active_session_id = 1;
  context.default_source = patchy::ui::MultiPagePdfSource::OpenDocuments;
  int asked = 0;
  context.document_missing_fonts = [&asked](std::int64_t session_id) {
    ++asked;
    return session_id == 2   ? QStringList{QStringLiteral("a")}
           : session_id == 3 ? QStringList{QStringLiteral("a"), QStringLiteral("b")}
                             : QStringList{};
  };
  context.resolve_missing_fonts = [] { return 0; };
  for (const int active_missing : {0, 1}) {
    context.missing_font_count = active_missing;
    context.active_session_id = active_missing == 0 ? 1 : 2;
    asked = 0;
    bool saw = false;
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw, active_missing](QDialog& dialog) {
      auto* check = child<QCheckBox>(dialog, "multiPagePdfMissingFontsCheck");
      auto* count = child<QLabel>(dialog, "multiPagePdfMissingFontsCountLabel");
      auto* resolve = child<QPushButton>(dialog, "multiPagePdfResolveMissingFontsButton");
      auto* list = child<QListWidget>(dialog, "multiPagePdfDocumentsList");
      auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
      if (check == nullptr || count == nullptr || resolve == nullptr || list == nullptr || canvas == nullptr) {
        dialog.reject();
        return;
      }
      CHECK(check->isVisible() && count->isVisible());
      CHECK(count->text().startsWith(QStringLiteral("The selected documents use 2 missing font")));
      CHECK(resolve->isVisible() == (active_missing > 0));
      if (active_missing > 0) {
        save_whole_pdf_options("ui_pdf_options_832_fu3_documents_missing_fonts", dialog);
      }
      list->item(2)->setSelected(false);
      QApplication::processEvents();
      CHECK(count->text().startsWith(QStringLiteral("The selected documents use 1 missing font")));
      list->item(1)->setSelected(false);
      QApplication::processEvents();
      CHECK(!check->isVisible() && !count->isVisible());
      list->item(2)->setSelected(true);
      QApplication::processEvents();
      CHECK(check->isVisible() && !resolve->isVisible());
      canvas->setChecked(true);
      QApplication::processEvents();
      CHECK(check->isVisible() == (active_missing > 0));
      CHECK(count->isVisible() == (active_missing > 0));
      if (active_missing > 0) {
        CHECK(count->text().startsWith(QStringLiteral("This document uses 1 missing font")));
        CHECK(resolve->isVisible());
      }
      saw = true;
      dialog.reject();
    });
    CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
    CHECK(saw);
    CHECK(asked == 3);  // once per document
  }
}

// A flat image has nothing to choose in Options, so the section is not there; recognized text
// alone brings it back. The section says Options, the window already says PDF (GitHub issue 832,
// follow-up 3).
void ui_pdf_options_section_hides_when_it_is_empty() {
  PdfOptionSettings restore;
  for (const bool recognized_text : {false, true}) {
    auto context = save_as_context();
    context.top_level_group_count = 0;
    context.layered = false;
    context.recognized_text_available = recognized_text;
    bool saw = false;
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw, recognized_text](QDialog& dialog) {
      auto* options = child<QGroupBox>(dialog, "multiPagePdfOptionsGroup");
      auto* groups = child<QRadioButton>(dialog, "multiPagePdfGroupsRadio");
      auto* canvas = child<QRadioButton>(dialog, "multiPagePdfCanvasRadio");
      if (options == nullptr || groups == nullptr || canvas == nullptr) {
        dialog.reject();
        return;
      }
      CHECK(options->title() == QStringLiteral("Options"));
      CHECK(options->isVisible() == recognized_text);
      for (const auto* name : {"multiPagePdfImagesGroup", "multiPagePdfSecurityGroup", "multiPagePdfPagesGroup"}) {
        auto* group = child<QGroupBox>(dialog, name);
        CHECK(group != nullptr && group->isVisible());
      }
      // The two choices this document does not have read as disabled.
      CHECK(!groups->isEnabled() && canvas->isEnabled());
      CHECK(groups->palette().color(QPalette::Disabled, QPalette::WindowText) !=
            canvas->palette().color(QPalette::Active, QPalette::WindowText));
      save_whole_pdf_options(recognized_text ? "ui_pdf_options_832_fu3_flat_recognized_text"
                                             : "ui_pdf_options_832_fu3_flat",
                             dialog);
      saw = true;
      dialog.accept();
    });
    const auto choice = patchy::ui::run_pdf_options_dialog(nullptr, context);
    CHECK(saw && choice.has_value());
    if (choice.has_value()) {
      CHECK(!choice->options.photoshop_layers && !choice->options.editable_layers);
    }
  }
}

// The space above Save and Cancel is the same in every variant of the dialog, when it opens and
// after rows show and hide, and the dialog is no taller than its content (GitHub issue 832,
// follow-up 4).
void ui_pdf_options_gap_above_buttons_is_the_same_everywhere() {
  PdfOptionSettings restore;
  using Source = patchy::ui::MultiPagePdfSource;
  constexpr int kGap = 12;
  // Every variant is measured before the check that can stop the test.
  std::string uneven;
  const auto check_gap = [&uneven](QDialog& dialog, const std::string& name) {
    for (int round = 0; round < 5; ++round) {
      QApplication::processEvents();
    }
    auto* scroll = child<QScrollArea>(dialog, "multiPagePdfBodyScroll");
    auto* security = child<QGroupBox>(dialog, "multiPagePdfSecurityGroup");
    auto* summary = child<QLabel>(dialog, "multiPagePdfSummaryLabel");
    auto* save = child<QPushButton>(dialog, "multiPagePdfExportButton");
    const auto bottom = [&dialog](const QWidget* widget) {
      return widget->mapTo(&dialog, QPoint(0, widget->height())).y();
    };
    // What ends above the buttons: the line that says what keeps Save off, else the last section,
    // or the scrolled part's edge where the screen is too short for all of it.
    const bool scrolls = scroll->verticalScrollBar()->maximum() > 0;
    const int above = summary->isVisible() ? bottom(summary) : scrolls ? bottom(scroll) : bottom(security);
    const int gap = save->mapTo(&dialog, QPoint(0, 0)).y() - above;
    const int content = pdf_options_content_height(dialog);
    std::printf("[INFO] PDF Options, %s: %d px above Save, %d of %d px high\n", name.c_str(), gap, dialog.height(),
                content);
    if (std::abs(gap - kGap) > 1 || dialog.height() > content) {
      uneven += name + "; ";
    }
  };
  // Under a themed window, as in the app: the sheet changes the heights of rows and sections.
  const auto parent = make_themed_dialog_parent();
  const auto run = [&parent](const patchy::ui::PdfOptionsDialogContext& context, const auto& body) {
    bool saw = false;
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&](QDialog& dialog) {
      body(dialog);
      saw = true;
      dialog.reject();
    });
    CHECK(!patchy::ui::run_pdf_options_dialog(parent.get(), context).has_value());
    CHECK(saw);
  };

  auto flat = save_as_context();
  flat.layered = false;
  flat.top_level_group_count = 0;
  run(flat, [&](QDialog& dialog) {
    check_gap(dialog, "flat image");
    patchy::test::ui::save_widget_artifact("ui_pdf_options_832_fu4_flat", dialog);
    auto* password = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
    password->setChecked(true);
    check_gap(dialog, "flat image with a password to enter");
    password->setChecked(false);
    check_gap(dialog, "flat image after the password");
  });

  auto layered = save_as_context();
  layered.artboard_count = 2;
  layered.hidden_group_count = 1;
  layered.documents = {{QStringLiteral("Poster"), 1}, {QStringLiteral("Cover"), 2}, {QStringLiteral("Back"), 3}};
  layered.active_session_id = 1;
  layered.resolve_missing_fonts = [] { return 2; };
  const std::pair<Source, const char*> choices[] = {{Source::Canvas, "multiPagePdfCanvasRadio"},
                                                    {Source::TopLevelGroups, "multiPagePdfGroupsRadio"},
                                                    {Source::Artboards, "multiPagePdfArtboardsRadio"},
                                                    {Source::OpenDocuments, "multiPagePdfDocumentsRadio"}};
  for (const int missing_fonts : {0, 2}) {
    layered.missing_font_count = missing_fonts;
    const std::string fonts = missing_fonts > 0 ? " with missing fonts" : "";
    for (const auto& [source, radio] : choices) {
      layered.default_source = source;
      run(layered, [&, opened = std::string(radio)](QDialog& dialog) {
        check_gap(dialog, opened + " as opened" + fonts);
        if (opened == "multiPagePdfDocumentsRadio" && missing_fonts == 0) {
          patchy::test::ui::save_widget_artifact("ui_pdf_options_832_fu4_documents", dialog);
        }
        for (const auto& [other_source, other] : choices) {
          child<QRadioButton>(dialog, other)->setChecked(true);
          check_gap(dialog, opened + " then " + other + fonts);
        }
      });
    }
  }
  if (!uneven.empty()) {
    std::printf("[INFO] Not %d px above Save, or taller than the content: %s\n", kGap, uneven.c_str());
  }
  CHECK(uneven.empty());
}

// Answers the dialog's show the way a Wayland compositor does: with the height its work area has
// room for, before the first paint.
class CompositorAnswer final : public QObject {
public:
  explicit CompositorAnswer(int height) : height_(height) { qApp->installEventFilter(this); }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Show && watched->objectName() == QStringLiteral("multiPagePdfExportDialog")) {
      auto* dialog = static_cast<QDialog*>(watched);
      QMetaObject::invokeMethod(
          dialog, [dialog, height = height_] { dialog->resize(dialog->width(), height); }, Qt::QueuedConnection);
    }
    return false;
  }

private:
  int height_;
};

// Save and Cancel stay on screen (GitHub issue 832, follow-up 3): the dialog takes the height the
// window system answers with instead of growing back, the body scrolls, ticking the password
// choice does not push it past that height where the window cannot move itself (Wayland), and its
// minimum height leaves the window system room. A dialog the user made shorter stays so.
void ui_pdf_options_height_fit_keeps_save_in_view() {
  PdfOptionSettings restore;
  const auto restore_platform =
      qScopeGuard([] { patchy::ui::set_pdf_options_compositor_places_for_testing(std::nullopt); });
  patchy::ui::set_pdf_options_compositor_places_for_testing(true);
  constexpr int kAnswer = 420;
  auto context = save_as_context();
  context.hidden_group_count = 1;
  context.missing_font_count = 2;
  context.resolve_missing_fonts = [] { return 2; };
  const auto buttons_in_view = [](QDialog& dialog) {
    auto* save = child<QPushButton>(dialog, "multiPagePdfExportButton");
    CHECK(save != nullptr && save->isVisible() &&
          dialog.rect().contains(QRect(save->mapTo(&dialog, QPoint(0, 0)), save->size())));
  };
  const auto settle = [] {
    for (int round = 0; round < 5; ++round) {
      QApplication::processEvents();
    }
  };
  bool saw = false;
  {
    CompositorAnswer answer(kAnswer);
    when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&](QDialog& dialog) {
      auto* scroll = child<QScrollArea>(dialog, "multiPagePdfBodyScroll");
      auto* password = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
      if (scroll == nullptr || password == nullptr) {
        dialog.reject();
        return;
      }
      settle();
      CHECK(dialog.height() == kAnswer);
      CHECK(dialog.minimumHeight() < kAnswer);
      CHECK(scroll->verticalScrollBar()->maximum() > 0);
      buttons_in_view(dialog);
      patchy::test::ui::save_widget_artifact("ui_pdf_options_832_fu3_short_screen", dialog);
      password->setChecked(true);
      settle();
      CHECK(dialog.height() == kAnswer);
      buttons_in_view(dialog);
      // The fields it opened are scrolled into view.
      auto* edit = child<QLineEdit>(dialog, "multiPagePdfPasswordEdit");
      CHECK(edit != nullptr && !edit->visibleRegion().isEmpty());
      password->setChecked(false);
      settle();
      CHECK(dialog.height() == kAnswer);
      saw = true;
      dialog.reject();
    });
    CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
  }
  CHECK(saw);

  // With room for everything it still never grows past the height it was first seen at.
  saw = false;
  auto flat = save_as_context();
  flat.layered = false;
  flat.top_level_group_count = 0;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&](QDialog& dialog) {
    auto* scroll = child<QScrollArea>(dialog, "multiPagePdfBodyScroll");
    auto* password = child<QCheckBox>(dialog, "multiPagePdfPasswordCheck");
    if (scroll == nullptr || password == nullptr) {
      dialog.reject();
      return;
    }
    settle();
    CHECK(scroll->verticalScrollBar()->maximum() == 0);
    const int shown = dialog.height();
    password->setChecked(true);
    settle();
    CHECK(dialog.height() == shown);
    CHECK(scroll->verticalScrollBar()->maximum() > 0);
    buttons_in_view(dialog);
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, flat).has_value());
  CHECK(saw);

  // Elsewhere the dialog grows with its content, up to the screen less the title bar.
  patchy::ui::set_pdf_options_compositor_places_for_testing(false);
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&](QDialog& dialog) {
    settle();
    if (auto* screen = dialog.screen(); screen != nullptr) {
      CHECK(dialog.frameGeometry().height() <= screen->availableGeometry().height());
    }
    buttons_in_view(dialog);
    dialog.resize(dialog.width(), 300);
    settle();
    CHECK(dialog.height() == 300);
    buttons_in_view(dialog);
    saw = true;
    dialog.reject();
  });
  CHECK(!patchy::ui::run_pdf_options_dialog(nullptr, context).has_value());
  CHECK(saw);

  // Room for a panel only where the window system may hide one.
  const QRect screen(0, 0, 1366, 768);
  const QRect without_panel(0, 0, 1366, 724);
  for (const auto& platform : {QStringLiteral("wayland"), QStringLiteral("wayland-egl"), QStringLiteral("xcb")}) {
    CHECK(patchy::ui::unreported_panel_allowance(platform, screen, screen) >= 48);
    CHECK(patchy::ui::unreported_panel_allowance(platform, screen, without_panel) == 0);
  }
  for (const auto& platform : {QStringLiteral("windows"), QStringLiteral("cocoa"), QStringLiteral("offscreen")}) {
    CHECK(patchy::ui::unreported_panel_allowance(platform, screen, screen) == 0);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_export_options_ui_tests() {
  return {
      {"ui_pdf_options_reopen_layers_hide_without_the_whole_canvas",
       ui_pdf_options_reopen_layers_hide_without_the_whole_canvas},
      {"ui_pdf_options_document_list_shows_under_its_choice_only",
       ui_pdf_options_document_list_shows_under_its_choice_only},
      {"ui_pdf_options_documents_choice_needs_two_documents", ui_pdf_options_documents_choice_needs_two_documents},
      {"ui_pdf_options_missing_fonts_follow_the_selected_documents",
       ui_pdf_options_missing_fonts_follow_the_selected_documents},
      {"ui_pdf_options_section_hides_when_it_is_empty", ui_pdf_options_section_hides_when_it_is_empty},
      {"ui_pdf_options_height_fit_keeps_save_in_view", ui_pdf_options_height_fit_keeps_save_in_view},
      {"ui_pdf_options_gap_above_buttons_is_the_same_everywhere",
       ui_pdf_options_gap_above_buttons_is_the_same_everywhere},
      {"ui_pdf_options_presets_set_quality_and_downsampling", ui_pdf_options_presets_set_quality_and_downsampling},
      {"ui_pdf_options_reopen_layers_and_open_password", ui_pdf_options_reopen_layers_and_open_password},
      {"ui_pdf_options_fits_a_short_screen", ui_pdf_options_fits_a_short_screen},
      {"ui_pdf_options_password_fields_show_when_ticked", ui_pdf_options_password_fields_show_when_ticked},
      {"ui_pdf_options_page_choices_put_artboards_after_groups",
       ui_pdf_options_page_choices_put_artboards_after_groups},
      {"ui_pdf_options_summary_shows_only_what_keeps_save_off", ui_pdf_options_summary_shows_only_what_keeps_save_off},
      {"ui_pdf_options_group_count_follows_hidden_groups", ui_pdf_options_group_count_follows_hidden_groups},
      {"ui_pdf_options_group_options_are_indented_under_their_choice",
       ui_pdf_options_group_options_are_indented_under_their_choice},
      {"ui_pdf_options_preset_sits_above_pages", ui_pdf_options_preset_sits_above_pages},
      {"ui_pdf_options_smallest_file_size_leaves_out_reopen_layers",
       ui_pdf_options_smallest_file_size_leaves_out_reopen_layers},
      {"ui_pdf_options_editing_an_image_setting_switches_to_custom",
       ui_pdf_options_editing_an_image_setting_switches_to_custom},
      {"ui_pdf_options_images_section_lines_up_compression_and_quality",
       ui_pdf_options_images_section_lines_up_compression_and_quality},
      {"ui_pdf_options_stored_compression_ids_keep_their_meaning",
       ui_pdf_options_stored_compression_ids_keep_their_meaning},
      {"ui_pdf_options_missing_font_line_offers_resolve_before_saving",
       ui_pdf_options_missing_font_line_offers_resolve_before_saving},
      {"ui_save_as_pdf_offers_resolve_missing_fonts", ui_save_as_pdf_offers_resolve_missing_fonts},
      {"ui_pdf_export_jpeg2000_pages_are_deterministic_and_reopen",
       ui_pdf_export_jpeg2000_pages_are_deterministic_and_reopen},
      {"ui_pdf_export_downsamples_above_the_target_only", ui_pdf_export_downsamples_above_the_target_only},
      {"ui_pdf_export_keeps_layers_and_password_to_a_unicode_path",
       ui_pdf_export_keeps_layers_and_password_to_a_unicode_path},
      {"ui_save_as_pdf_keeps_layers_and_password", ui_save_as_pdf_keeps_layers_and_password},
  };
}
