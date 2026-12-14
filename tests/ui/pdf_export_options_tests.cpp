// PDF Options' presets with downsampling, layers kept for reopening and the open password
// (GitHub issue 832; docs/pdf.md "Presets and downsampling" and "Finishing pass",
// docs/pdf-photoshop-layers.md "Writing").
#include "core/document.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_photoshop_layers.hpp"
#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"
#include "ui/multipage_pdf_export_dialog.hpp"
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
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTemporaryDir>
#include <memory>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace patchy::test::ui;

// Every settings key the dialog writes, put back afterwards.
struct PdfOptionSettings {
  SettingsValueRestorer preset{QStringLiteral("saveOptions/pdfPreset")};
  SettingsValueRestorer quality{QStringLiteral("saveOptions/pdfImageQuality")};
  SettingsValueRestorer lossless{QStringLiteral("saveOptions/pdfLossless")};
  SettingsValueRestorer downsample{QStringLiteral("saveOptions/pdfDownsamplePpi")};
  SettingsValueRestorer reopen{QStringLiteral("saveOptions/pdfKeepLayersForReopening")};
  SettingsValueRestorer source{QStringLiteral("exportOptions/multiPagePdfSource")};
  SettingsValueRestorer editable{QStringLiteral("exportOptions/multiPagePdfEditableLayers")};
  PdfOptionSettings() {
    auto settings = patchy::ui::app_settings();
    for (const auto* key : {"saveOptions/pdfPreset", "saveOptions/pdfImageQuality", "saveOptions/pdfLossless",
                            "saveOptions/pdfDownsamplePpi", "saveOptions/pdfKeepLayersForReopening"}) {
      settings.remove(QLatin1String(key));
    }
  }
};

patchy::ui::PdfOptionsDialogContext save_as_context() {
  patchy::ui::PdfOptionsDialogContext context;
  context.title = QStringLiteral("PDF Options");
  context.accept_text = QStringLiteral("Save");
  context.file_name = QStringLiteral("Stamp.pdf");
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

// A preset sets the downsampling and the quality together and locks both; Custom opens them
// and remembers its own; an install that chose a quality before presets keeps it as Custom.
void ui_pdf_options_presets_set_quality_and_downsampling() {
  PdfOptionSettings restore;
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("print"));
  patchy::ui::app_settings().setValue(QStringLiteral("saveOptions/pdfImageQuality"), QStringLiteral("lossless"));
  CHECK(patchy::ui::stored_pdf_preset_id() == QStringLiteral("custom"));
  patchy::ui::app_settings().remove(QStringLiteral("saveOptions/pdfImageQuality"));

  bool saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* preset = child<QComboBox>(dialog, "multiPagePdfPresetCombo");
    auto* quality = child<QComboBox>(dialog, "multiPagePdfImageQualityCombo");
    auto* downsample = child<QComboBox>(dialog, "multiPagePdfDownsampleCombo");
    if (preset == nullptr || quality == nullptr || downsample == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(preset->count() == 4);
    CHECK(preset->currentData().toString() == QStringLiteral("print"));
    CHECK(!quality->isEnabled() && !downsample->isEnabled());
    CHECK(quality->currentData().toString() == QStringLiteral("high"));
    CHECK(downsample->currentData().toInt() == 0);
    preset->setCurrentIndex(preset->findData(QStringLiteral("smallest")));
    QApplication::processEvents();
    CHECK(quality->currentData().toString() == QStringLiteral("medium"));
    CHECK(downsample->currentData().toInt() == 150);
    CHECK(!quality->isEnabled());
    preset->setCurrentIndex(preset->findData(QStringLiteral("custom")));
    QApplication::processEvents();
    CHECK(quality->isEnabled() && downsample->isEnabled());
    // Custom starts from what the preset showed.
    CHECK(downsample->currentData().toInt() == 150);
    downsample->setCurrentIndex(downsample->findData(200));
    quality->setCurrentIndex(quality->findData(QStringLiteral("lossless")));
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
  patchy::ui::ImageSaveOptions save_options;
  patchy::ui::apply_pdf_choice_to_save_options(*standard, save_options);
  CHECK(save_options.pdf_downsample_ppi == 300);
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
    CHECK(!reopen->isEnabled());
    CHECK(reopen_note->text().contains(QStringLiteral("whole canvas")));
    canvas->setChecked(true);
    QApplication::processEvents();
    CHECK(reopen->isEnabled());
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
  auto context = save_as_context();
  context.reopen_layers_unavailable = QStringLiteral("Not available for a 32-bit document.");
  saw = false;
  when_dialog_visible(QStringLiteral("multiPagePdfExportDialog"), [&saw](QDialog& dialog) {
    auto* reopen = child<QCheckBox>(dialog, "multiPagePdfReopenLayersCheck");
    auto* reopen_note = child<QLabel>(dialog, "multiPagePdfReopenLayersNote");
    if (reopen != nullptr && reopen_note != nullptr) {
      CHECK(!reopen->isEnabled());
      CHECK(reopen_note->text().contains(QStringLiteral("32-bit")));
    }
    saw = true;
    dialog.accept();
  });
  const auto deep_choice = patchy::ui::run_pdf_options_dialog(nullptr, context);
  CHECK(saw && deep_choice.has_value() && !deep_choice->options.photoshop_layers);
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
// image writer and from Qt's engine alike.
void ui_pdf_export_keeps_layers_and_password_to_a_unicode_path() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"pdf-finish");
  const auto path = patchy::ui::to_qstring(
      dir / patchy::test::unicode_path_piece(std::u8string(patchy::test::kUnicodeCombinedStem) + u8".pdf"));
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

}  // namespace

std::vector<patchy::test::TestCase> pdf_export_options_ui_tests() {
  return {
      {"ui_pdf_options_presets_set_quality_and_downsampling", ui_pdf_options_presets_set_quality_and_downsampling},
      {"ui_pdf_options_reopen_layers_and_open_password", ui_pdf_options_reopen_layers_and_open_password},
      {"ui_pdf_export_downsamples_above_the_target_only", ui_pdf_export_downsamples_above_the_target_only},
      {"ui_pdf_export_keeps_layers_and_password_to_a_unicode_path",
       ui_pdf_export_keeps_layers_and_password_to_a_unicode_path},
      {"ui_save_as_pdf_keeps_layers_and_password", ui_save_as_pdf_keeps_layers_and_password},
  };
}
