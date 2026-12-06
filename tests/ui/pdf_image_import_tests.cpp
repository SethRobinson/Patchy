// Import PDF's Images choice (GitHub issue 777, docs/pdf-import.md "Images"): the dialog
// lists the file's embedded images once each, and every picked image opens as its own
// untitled document "<file>-<n>" at its own pixel size, marked modified, with Save As
// suggesting the type the image has in the PDF. The PDFs are built here.

#include "core/layer.hpp"
#include "import_print_resolution_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/pdf_image_import.hpp"
#include "ui/pdf_import.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QBuffer>
#include <QByteArray>
#include <QCheckBox>
#include <QColor>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QImageWriter>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>

#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using patchy::test::ui::ensure_artifact_dir;
using patchy::test::ui::show_window;
using patchy::ui::MainWindowTestAccess;

// A whole PDF from its numbered objects (object 1 is the catalog), the cross-reference
// offsets computed. Its own copy: the shared helper exists only in builds with Qt PDF, and
// reading a PDF's images needs none.
QByteArray pdf_from_objects(const std::vector<std::string>& objects) {
  std::string pdf = "%PDF-1.7\n";
  std::vector<std::size_t> offsets;
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const std::size_t xref_offset = pdf.size();
  pdf += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    pdf += QStringLiteral("%1 00000 n \n").arg(offset, 10, 10, QLatin1Char('0')).toStdString();
  }
  pdf += "trailer\n<</Size " + std::to_string(objects.size() + 1) + "/Root 1 0 R>>\nstartxref\n" +
         std::to_string(xref_offset) + "\n%%EOF\n";
  return QByteArray::fromStdString(pdf);
}

std::string stream_object(const std::string& dict_entries, const std::string& data) {
  return "<<" + dict_entries + "/Length " + std::to_string(data.size()) + ">>\nstream\n" + data + "\nendstream";
}

std::string image_object(int width, int height, const std::string& entries, const std::string& data) {
  return stream_object("/Type/XObject/Subtype/Image/Width " + std::to_string(width) + "/Height " +
                           std::to_string(height) + entries,
                       data);
}

// A real JPEG of one flat colour that records 300 ppi, as a PDF stream's bytes.
std::string jpeg_bytes(int width, int height, QColor color) {
  QImage image(width, height, QImage::Format_RGB888);
  image.fill(color);
  image.setDotsPerMeterX(11811);
  image.setDotsPerMeterY(11811);
  QByteArray encoded;
  QBuffer buffer(&encoded);
  buffer.open(QIODevice::WriteOnly);
  QImageWriter writer(&buffer, "jpeg");
  writer.setQuality(95);
  CHECK(writer.write(image));
  return encoded.toStdString();
}

// One page that paints: a 4 x 2 RGB image behind a soft mask (twice), an 8 x 6 JPEG, and a
// 6 x 6 JPEG behind a soft mask. Three images, one of them painted twice.
QByteArray three_image_pdf() {
  std::string rgb;
  for (int index = 0; index < 8; ++index) {
    rgb += std::string({'\xC8', '\x32', '\x14'});  // 200, 50, 20
  }
  const std::string rgb_mask({'\xFF', '\xFF', '\xFF', '\xFF', '\x00', '\x00', '\x80', '\x80'});
  const std::string jpeg_mask(36, '\x40');
  const std::string content = "q 40 0 0 20 0 0 cm /Im0 Do Q q 40 0 0 20 50 0 cm /Im0 Do Q "
                              "q 40 0 0 30 0 40 cm /Photo Do Q q 30 0 0 30 50 40 cm /Cut Do Q\n";
  return pdf_from_objects({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</XObject<</Im0 5 0 R/Photo 7 0 R/Cut 8 0 R>>>>>>",
      stream_object("", content),
      image_object(4, 2, "/ColorSpace/DeviceRGB/BitsPerComponent 8/SMask 6 0 R", rgb),
      image_object(4, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8", rgb_mask),
      image_object(8, 6, "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode",
                   jpeg_bytes(8, 6, QColor(20, 120, 220))),
      image_object(6, 6, "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode/SMask 9 0 R",
                   jpeg_bytes(6, 6, QColor(240, 240, 40))),
      image_object(6, 6, "/ColorSpace/DeviceGray/BitsPerComponent 8", jpeg_mask),
  });
}

void write_file(const QString& path, const QByteArray& bytes) {
  ensure_artifact_dir();
  QFile::remove(path);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  file.write(bytes);
}

// The non-interactive readers behind the scripting calls.
void ui_pdf_images_load_without_the_dialog() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_images_load.pdf");
  write_file(path, three_image_pdf());
  QString error;
  const auto list = patchy::ui::list_pdf_images(path, QString(), &error);
  CHECK(list.has_value());
  if (!list.has_value()) {
    return;
  }
  CHECK(list->size() == 3U);
  CHECK(list->size() == 3U && (*list)[0].has_mask && !(*list)[0].jpeg && (*list)[1].jpeg && !(*list)[1].has_mask);

  const auto picked = patchy::ui::load_pdf_images(path, {2, 0}, QString(), &error);
  CHECK(picked.has_value());
  if (picked.has_value()) {
    CHECK(picked->size() == 2U);
    CHECK(picked->size() == 2U && (*picked)[0].title == QStringLiteral("ui_pdf_images_load-3"));
    CHECK(picked->size() == 2U && (*picked)[0].save_extension == QStringLiteral("png"));
    CHECK(picked->size() == 2U && (*picked)[1].title == QStringLiteral("ui_pdf_images_load-1"));
    CHECK(picked->size() == 2U && (*picked)[1].document.width() == 4);
  }
  const auto all = patchy::ui::load_pdf_images(path, {}, QString(), &error);
  CHECK(all.has_value() && all->size() == 3U);
  CHECK(all.has_value() && all->size() == 3U && (*all)[1].save_extension == QStringLiteral("jpg"));
  // Transparency stays in the layer's alpha unless a layer mask is asked for.
  CHECK(all.has_value() && all->size() == 3U && !(*all)[0].document.layers()[0].mask().has_value());
  CHECK(all.has_value() && all->size() == 3U && (*all)[0].document.layers()[0].pixels().format().channels == 4);

  // As a layer mask: the image with a soft mask becomes opaque colour plus the mask, the
  // opaque JPEG is as before and gets no mask, and the suggested type does not change.
  const auto masked = patchy::ui::load_pdf_images(path, {0, 1}, QString(), &error, /*alpha_as_layer_mask=*/true);
  CHECK(masked.has_value() && masked->size() == 2U);
  if (masked.has_value() && masked->size() == 2U) {
    const auto& layer = (*masked)[0].document.layers()[0];
    CHECK(layer.mask().has_value());
    CHECK(layer.pixels().format().channels == 3);
    CHECK((*masked)[0].save_extension == QStringLiteral("png"));
    CHECK(!(*masked)[1].document.layers()[0].mask().has_value());
    CHECK((*masked)[1].save_extension == QStringLiteral("jpg"));
  }

  error.clear();
  CHECK(!patchy::ui::load_pdf_images(path, {3}, QString(), &error).has_value());
  CHECK(!error.isEmpty());
  error.clear();
  CHECK(!patchy::ui::list_pdf_images(QStringLiteral("test-artifacts/no-such-file.pdf"), QString(), &error).has_value());
  CHECK(!error.isEmpty());
}

// app.pdfImages and app.openPdfImages (docs/scripting-api-changes.md).
void ui_script_pdf_images_list_and_open() {
  const auto path = QStringLiteral("test-artifacts/ui_script_pdf_images.pdf");
  write_file(path, three_image_pdf());
  const auto absolute = QDir().absoluteFilePath(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  CHECK(patchy::test::ui::scripting_support::run_script(window, QStringLiteral(R"JS(
    var path = '%1';
    var list = app.pdfImages(path);
    if (list.length !== 3) throw new Error('listed ' + list.length);
    var first = list[0];
    if (first.number !== 1 || first.page !== 1 || first.width !== 4 || first.height !== 2 ||
        first.type !== 'png' || first.hasMask !== true) throw new Error('first: ' + JSON.stringify(first));
    if (list[1].type !== 'jpeg' || list[1].hasMask !== false || list[1].number !== 2) {
      throw new Error('second: ' + JSON.stringify(list[1]));
    }
    var picked = app.openPdfImages(path, [3, 1]);
    if (picked.length !== 2) throw new Error('opened ' + picked.length);
    if (picked[0].name !== 'ui_script_pdf_images-3' || picked[1].name !== 'ui_script_pdf_images-1') {
      throw new Error('names: ' + picked[0].name + ', ' + picked[1].name);
    }
    if (picked[1].width !== 4 || picked[1].height !== 2 || picked[1].path !== '') throw new Error('document');
    if (app.openPdfImages(path, []).length !== 0) throw new Error('empty list opened something');
    var all = app.openPdfImages(path);
    if (all.length !== 3 || all[1].name !== 'ui_script_pdf_images-2') throw new Error('all');
    var threw = false;
    try { app.openPdfImages(path, [4]); } catch (e) { threw = true; }
    if (!threw) throw new Error('image 4 accepted');
    threw = false;
    try { app.openPdfImages(path, [0]); } catch (e) { threw = true; }
    if (!threw) throw new Error('number 0 accepted');
    threw = false;
    try { app.pdfImages(path + '.missing'); } catch (e) { threw = true; }
    if (!threw) throw new Error('missing file listed');
    // Transparency is layer alpha unless transparencyAsLayerMask asks for a layer mask; an
    // image without transparency never gets one.
    if (picked[1].layers[0].getLayerMask() !== null) throw new Error('mask without the option');
    var masked = app.openPdfImages(path, [1, 2], { transparencyAsLayerMask: true });
    if (masked.length !== 2) throw new Error('masked opened ' + masked.length);
    var mask = masked[0].layers[0].getLayerMask();
    if (mask === null || mask.width !== 4 || mask.height !== 2) throw new Error('mask: ' + JSON.stringify(mask));
    if (masked[1].layers[0].getLayerMask() !== null) throw new Error('opaque image got a mask');
    if (app.openPdfImages(path, null, { transparencyAsLayerMask: false })[0].layers[0].getLayerMask() !== null) {
      throw new Error('mask with the option off');
    }
    console.log('pdf-images-ok');
  )JS")
                                           .arg(absolute)));
  CHECK(patchy::test::ui::scripting_support::backlog_contains(window, QStringLiteral("pdf-images-ok")));
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 10);
}

#if defined(PATCHY_HAVE_QT_PDF)

using patchy::test::ui::find_top_level_dialog;
using patchy::test::ui::process_events_until;
using patchy::test::ui::require_action;
using patchy::test::ui::save_widget_artifact;
using patchy::test::ui::when_dialog_visible;
using patchy::test::ui::import_print_resolution_support::drive_modal_dialog;

// The file name File > Save As suggests for the active document; the dialog is cancelled.
QString suggested_save_as_name(patchy::ui::MainWindow& window) {
  QString name;
  when_dialog_visible(QStringLiteral("saveAsFileDialog"), [&name](QDialog& shown) {
    if (auto* edit = shown.findChild<QLineEdit*>(QStringLiteral("fileNameEdit")); edit != nullptr) {
      name = edit->text();
    }
    shown.reject();
  });
  require_action(window, "fileSaveAsAction")->trigger();
  return name;
}

struct ImagesDialog {
  QDialog* dialog{nullptr};
  QRadioButton* pages_radio{nullptr};
  QRadioButton* images_radio{nullptr};
  QStackedWidget* lists{nullptr};
  QListWidget* pages{nullptr};
  QListWidget* images{nullptr};
  QWidget* page_options{nullptr};
  QPushButton* select_all{nullptr};
  QCheckBox* mask_check{nullptr};
  QLabel* size_label{nullptr};
  QPushButton* import_button{nullptr};
  QTimer* thumbnails{nullptr};

  [[nodiscard]] bool found() const {
    return dialog != nullptr && pages_radio != nullptr && images_radio != nullptr && lists != nullptr &&
           pages != nullptr && images != nullptr && page_options != nullptr && select_all != nullptr &&
           mask_check != nullptr && size_label != nullptr && import_button != nullptr && thumbnails != nullptr;
  }
};

// The Images view's "Open image transparency as a layer mask" starts from its own stored
// tick, else from the Preferences choice for image files. Both are put back when a test
// ends, and both start off (the shipped defaults) so no earlier test decides the result.
struct ImagesMaskSettingsGuard {
  ImagesMaskSettingsGuard() {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("imports/pdfImagesAlphaAsMask"));
    settings.setValue(QStringLiteral("imports/flatAlphaAsLayerMask"), false);
    settings.sync();
  }
  patchy::test::ui::SettingsValueRestorer own{QStringLiteral("imports/pdfImagesAlphaAsMask")};
  patchy::test::ui::SettingsValueRestorer files{QStringLiteral("imports/flatAlphaAsLayerMask")};
};

// True when `color` is one of the transparency checkerboard's two squares.
bool is_checkerboard_square(QRgb color) {
  return qAlpha(color) == 255 && (color == patchy::ui::checkerboard_dark_square().rgb() ||
                                  color == patchy::ui::checkerboard_light_square().rgb());
}

// Runs the body of a dialog step. A failed CHECK inside it is recorded and closes the dialog
// (a throw must not cross Qt's event dispatch, and an open dialog would hold the test until
// its time limit); the test then fails on the recorded message.
template <typename Body>
bool run_dialog_step(QDialog& dialog, Body&& body) {
  try {
    body();
  } catch (const std::exception& error) {
    patchy::test::report_failure(error.what());
    dialog.reject();
  }
  return true;
}

ImagesDialog find_images_dialog() {
  ImagesDialog found;
  found.dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
  if (found.dialog == nullptr) {
    return found;
  }
  found.pages_radio = found.dialog->findChild<QRadioButton*>(QStringLiteral("pdfImportPagesRadio"));
  found.images_radio = found.dialog->findChild<QRadioButton*>(QStringLiteral("pdfImportImagesRadio"));
  found.lists = found.dialog->findChild<QStackedWidget*>(QStringLiteral("pdfImportLists"));
  found.pages = found.dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
  found.images = found.dialog->findChild<QListWidget*>(QStringLiteral("pdfImportImagesList"));
  found.page_options = found.dialog->findChild<QWidget*>(QStringLiteral("pdfImportPageOptions"));
  found.select_all = found.dialog->findChild<QPushButton*>(QStringLiteral("pdfImportSelectAllButton"));
  found.mask_check = found.dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportImagesMaskCheck"));
  found.size_label = found.dialog->findChild<QLabel*>(QStringLiteral("pdfImportSizeLabel"));
  found.import_button = found.dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
  found.thumbnails = found.dialog->findChild<QTimer*>(QStringLiteral("pdfImportImageThumbnailTimer"));
  return found;
}

void ui_pdf_import_images_open_as_untitled_documents() {
  // A dot in the name: the title is the name without ".pdf" only, and Save As must keep
  // "ui_pdf.images-1" whole instead of taking ".images-1" for an extension.
  const auto path = QStringLiteral("test-artifacts/ui_pdf.images.pdf");
  write_file(path, three_image_pdf());
  const ImagesMaskSettingsGuard mask_settings;
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &clicked] {
    // Pages is the default and nothing about the images is read until Images is chosen.
    CHECK(ui.pages_radio->isChecked() && !ui.images_radio->isChecked());
    CHECK(ui.pages_radio->isVisible() && ui.images_radio->isVisible());
    CHECK(ui.lists->currentWidget() == ui.pages);
    CHECK(ui.images->count() == 0);
    CHECK(ui.page_options->isVisible());
    CHECK(!ui.mask_check->isVisible());
    const auto pages_button_text = ui.select_all->text();
    const int options_width = ui.page_options->width();

    ui.images_radio->click();
    QApplication::processEvents();
    CHECK(ui.lists->currentWidget() == ui.images);
    CHECK(!ui.page_options->isVisible());
    // The Images view's one option, off until the user ticks it.
    CHECK(ui.mask_check->isVisible());
    CHECK(!ui.mask_check->isChecked());
    CHECK(ui.select_all->text() != pages_button_text);
    // The image painted twice is listed once; the soft masks are no entries of their own.
    CHECK(ui.images->count() == 3);
    CHECK(ui.images->selectedItems().size() == 3);
    CHECK(ui.images->item(0)->text().startsWith(QStringLiteral("ui_pdf.images-1\n")));
    CHECK(ui.images->item(0)->text().contains(QStringLiteral("4 x 2")));
    CHECK(ui.images->item(1)->text().startsWith(QStringLiteral("ui_pdf.images-2\n")));
    CHECK(ui.images->item(1)->text().contains(QStringLiteral("8 x 6")));
    CHECK(ui.images->item(2)->text().startsWith(QStringLiteral("ui_pdf.images-3\n")));
    CHECK(ui.size_label->text().startsWith(QStringLiteral("3 document")));
    CHECK(ui.import_button->isEnabled());
    // The options column keeps its width without the page options.
    QApplication::processEvents();
    CHECK(ui.size_label->width() >= options_width - 2);

    // The thumbnails arrive one per timer tick, after the list is up.
    CHECK(process_events_until([&ui] { return !ui.thumbnails->isActive(); }, 10000));
    for (int row = 0; row < ui.images->count(); ++row) {
      const QImage thumbnail = ui.images->item(row)->icon().pixmap(96, 96).toImage();
      bool painted = false;
      for (int y = 0; y < thumbnail.height() && !painted; ++y) {
        for (int x = 0; x < thumbnail.width() && !painted; ++x) {
          painted = qAlpha(thumbnail.pixel(x, y)) != 0;
        }
      }
      CHECK(painted);
      // A selected row shows the picture's own colours, not a highlight wash over them.
      CHECK(ui.images->item(row)->icon().pixmap(96, 96, QIcon::Selected).toImage() == thumbnail);
    }
    {
      // A picture with transparency sits on the transparency checkerboard: the 4 x 2 image's
      // lower left quarter is fully masked out, so the squares show there, and where the
      // mask is opaque the picture's own colour does. The thumbnail itself is opaque.
      const QImage masked =
          ui.images->item(0)->icon().pixmap(96, 96).toImage().convertToFormat(QImage::Format_ARGB32);
      CHECK(masked.width() == 96 && masked.height() == 48);
      if (masked.width() == 96 && masked.height() == 48) {
        CHECK(is_checkerboard_square(masked.pixel(4, 44)));
        CHECK(is_checkerboard_square(masked.pixel(12, 44)));
        CHECK(masked.pixel(4, 44) != masked.pixel(12, 44));  // two neighbouring squares
        CHECK(masked.pixel(48, 6) == qRgb(200, 50, 20));
        CHECK(!is_checkerboard_square(masked.pixel(48, 6)));
      }
      // An opaque picture is drawn as before: its own pixels, no squares.
      const QImage opaque =
          ui.images->item(1)->icon().pixmap(96, 96).toImage().convertToFormat(QImage::Format_ARGB32);
      const QRgb center = opaque.pixel(opaque.width() / 2, opaque.height() / 2);
      CHECK(qAlpha(center) == 255 && !is_checkerboard_square(center));
      CHECK(std::abs(qBlue(center) - 220) <= 6);
    }

    // No selection, no import; Select All Images brings the three back.
    ui.images->clearSelection();
    QApplication::processEvents();
    CHECK(!ui.import_button->isEnabled());
    ui.select_all->click();
    QApplication::processEvents();
    CHECK(ui.images->selectedItems().size() == 3);
    CHECK(ui.import_button->isEnabled());

    // Back to Pages and to Images again: the page list and its options return, the image
    // list is not built a second time.
    ui.pages_radio->click();
    QApplication::processEvents();
    CHECK(ui.lists->currentWidget() == ui.pages);
    CHECK(ui.page_options->isVisible());
    CHECK(ui.select_all->text() == pages_button_text);
    ui.images_radio->click();
    QApplication::processEvents();
    CHECK(ui.images->count() == 3);
    CHECK(ui.images->selectedItems().size() == 3);

    save_widget_artifact("ui_pdf_import_images_dialog", *ui.dialog);
    ui.import_button->click();
    *clicked = true;
    });
  };
  drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 3);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 3) {
    return;
  }
  // Three untitled documents named after the file and the image's number; the first is active.
  CHECK(MainWindowTestAccess::session_title(window, sessions_before) == QStringLiteral("ui_pdf.images-1"));
  CHECK(MainWindowTestAccess::session_title(window, sessions_before + 1) == QStringLiteral("ui_pdf.images-2"));
  CHECK(MainWindowTestAccess::session_title(window, sessions_before + 2) == QStringLiteral("ui_pdf.images-3"));
  auto& first = MainWindowTestAccess::session_document(window, sessions_before);
  auto& second = MainWindowTestAccess::session_document(window, sessions_before + 1);
  auto& third = MainWindowTestAccess::session_document(window, sessions_before + 2);
  CHECK(&MainWindowTestAccess::document(window) == &first);
  CHECK(MainWindowTestAccess::active_session_path(window).isEmpty());

  // Each at its image's own pixel size (not the 40 x 20 pt it is placed at), one layer.
  CHECK(first.width() == 4 && first.height() == 2);
  CHECK(second.width() == 8 && second.height() == 6);
  CHECK(third.width() == 6 && third.height() == 6);
  CHECK(first.layers().size() == 1U && second.layers().size() == 1U && third.layers().size() == 1U);
  CHECK(first.layers().size() == 1U && first.layers()[0].name() == "ui_pdf.images-1");
  // The resolution the image would open at as a file of its own, whatever size the page
  // placed it at: the untagged default, or the density the JPEG records.
  CHECK(std::abs(first.print_settings().horizontal_ppi - 72.0) < 0.01);
  CHECK(std::abs(second.print_settings().horizontal_ppi - 300.0) < 1.0);

  // Colours as stored, alpha from the soft mask: the top row opaque, the bottom row clear
  // then half.
  const QImage first_image = patchy::ui::qimage_from_document(first, true).convertToFormat(QImage::Format_ARGB32);
  CHECK(first_image.pixel(0, 0) == qRgba(200, 50, 20, 255));
  CHECK(qAlpha(first_image.pixel(0, 1)) == 0);
  CHECK(qAlpha(first_image.pixel(2, 1)) == 128);
  CHECK(qRed(first_image.pixel(2, 1)) == 200);
  // The JPEG decodes to its colour (within what JPEG keeps) and is opaque.
  const QImage second_image = patchy::ui::qimage_from_document(second, true).convertToFormat(QImage::Format_ARGB32);
  const QRgb photo = second_image.pixel(4, 3);
  CHECK(qAlpha(photo) == 255);
  CHECK(std::abs(qRed(photo) - 20) <= 6 && std::abs(qGreen(photo) - 120) <= 6 && std::abs(qBlue(photo) - 220) <= 6);
  // The JPEG behind a soft mask takes the mask's alpha.
  const QImage third_image = patchy::ui::qimage_from_document(third, true).convertToFormat(QImage::Format_ARGB32);
  CHECK(qAlpha(third_image.pixel(3, 3)) == 64);
  CHECK(std::abs(qRed(third_image.pixel(3, 3)) - 240) <= 6 && std::abs(qBlue(third_image.pixel(3, 3)) - 40) <= 6);

  // Each is in no file yet: marked modified (closing asks), and the tab says so.
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  if (tabs == nullptr) {
    return;
  }
  CHECK(tabs->count() == static_cast<int>(sessions_before + 3));
  for (std::size_t index = 0; index < 3U; ++index) {
    MainWindowTestAccess::activate_session(window, sessions_before + index);
    QApplication::processEvents();
    CHECK(MainWindowTestAccess::active_session_is_modified(window));
  }

  // Save As suggests the type the image has in the PDF: PNG for the Flate image, JPEG for
  // the JPEG, and PNG for the JPEG a soft mask makes transparent (a JPEG file cannot keep that).
  MainWindowTestAccess::activate_session(window, sessions_before);
  QApplication::processEvents();
  CHECK(suggested_save_as_name(window) == QStringLiteral("ui_pdf.images-1.png"));
  MainWindowTestAccess::activate_session(window, sessions_before + 1);
  QApplication::processEvents();
  CHECK(suggested_save_as_name(window) == QStringLiteral("ui_pdf.images-2.jpg"));
  MainWindowTestAccess::activate_session(window, sessions_before + 2);
  QApplication::processEvents();
  CHECK(suggested_save_as_name(window) == QStringLiteral("ui_pdf.images-3.png"));
}

// Only the picked images open, and they keep the numbers the list gave them.
void ui_pdf_import_images_open_only_the_picked_ones() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_images_picked.pdf");
  write_file(path, three_image_pdf());
  const ImagesMaskSettingsGuard mask_settings;
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &clicked] {
      ui.images_radio->click();
      QApplication::processEvents();
      CHECK(ui.images->count() == 3);
      ui.images->clearSelection();
      ui.images->item(1)->setSelected(true);
      ui.images->item(2)->setSelected(true);
      QApplication::processEvents();
      CHECK(ui.size_label->text().startsWith(QStringLiteral("2 document")));
      ui.import_button->click();
      *clicked = true;
    });
  };
  drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 2);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 2) {
    return;
  }
  CHECK(MainWindowTestAccess::session_title(window, sessions_before) == QStringLiteral("ui_pdf_images_picked-2"));
  CHECK(MainWindowTestAccess::session_title(window, sessions_before + 1) == QStringLiteral("ui_pdf_images_picked-3"));
  CHECK(MainWindowTestAccess::document(window).width() == 8);
}

// "Open image transparency as a layer mask": an image with transparency opens as an opaque
// layer with its full colours and a layer mask that is the soft mask; an opaque image is
// unchanged; the tick is remembered for the next import.
void ui_pdf_import_images_open_transparency_as_layer_mask() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_images_mask.pdf");
  write_file(path, three_image_pdf());
  const ImagesMaskSettingsGuard mask_settings;
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &clicked] {
      ui.images_radio->click();
      QApplication::processEvents();
      CHECK(ui.images->count() == 3);
      CHECK(ui.mask_check->isVisible() && !ui.mask_check->isChecked());
      CHECK(!ui.mask_check->toolTip().isEmpty());
      ui.mask_check->click();
      CHECK(ui.mask_check->isChecked());
      // The option changes what opens, not what the list shows or counts.
      CHECK(ui.size_label->text().startsWith(QStringLiteral("3 document")));
      save_widget_artifact("ui_pdf_import_images_mask_option", *ui.dialog);
      ui.import_button->click();
      *clicked = true;
    });
  };
  drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 3);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 3) {
    return;
  }
  const auto& first = std::as_const(MainWindowTestAccess::session_document(window, sessions_before));
  const auto& second = std::as_const(MainWindowTestAccess::session_document(window, sessions_before + 1));
  const auto& third = std::as_const(MainWindowTestAccess::session_document(window, sessions_before + 2));
  CHECK(first.layers().size() == 1U && second.layers().size() == 1U && third.layers().size() == 1U);
  if (first.layers().size() != 1U || second.layers().size() != 1U || third.layers().size() != 1U) {
    return;
  }

  // The Flate image: every pixel keeps the colour the PDF stores, the fully masked ones
  // included, in a layer without alpha; the mask is the soft mask, value for value.
  const auto& layer = first.layers()[0];
  CHECK(layer.pixels().format().channels == 3);
  CHECK(layer.mask().has_value());
  if (layer.mask().has_value() && layer.pixels().format().channels == 3) {
    const auto& mask = *layer.mask();
    CHECK(mask.bounds.width == 4 && mask.bounds.height == 2);
    CHECK(mask.pixels.width() == 4 && mask.pixels.height() == 2 && mask.pixels.format().channels == 1);
    CHECK(!mask.disabled);
    const int expected[2][4] = {{255, 255, 255, 255}, {0, 0, 128, 128}};
    for (int y = 0; y < 2; ++y) {
      for (int x = 0; x < 4; ++x) {
        CHECK(mask.pixels.pixel(x, y)[0] == expected[y][x]);
        const auto* color = layer.pixels().pixel(x, y);
        CHECK(color[0] == 200 && color[1] == 50 && color[2] == 20);
      }
    }
  }
  // What the document shows is what the alpha result shows.
  const QImage first_image = patchy::ui::qimage_from_document(first, true).convertToFormat(QImage::Format_ARGB32);
  CHECK(first_image.pixel(0, 0) == qRgba(200, 50, 20, 255));
  CHECK(qAlpha(first_image.pixel(0, 1)) == 0);
  CHECK(qAlpha(first_image.pixel(2, 1)) == 128);

  // The opaque JPEG has no transparency: no mask, nothing changed.
  CHECK(!second.layers()[0].mask().has_value());
  CHECK(second.layers()[0].pixels().format().channels == 3);
  // The JPEG behind a soft mask: its decoded colours, opaque, plus the mask.
  CHECK(third.layers()[0].mask().has_value());
  CHECK(third.layers()[0].pixels().format().channels == 3);
  if (third.layers()[0].mask().has_value()) {
    CHECK(third.layers()[0].mask()->pixels.pixel(3, 3)[0] == 64);
  }
  const QImage third_image = patchy::ui::qimage_from_document(third, true).convertToFormat(QImage::Format_ARGB32);
  CHECK(qAlpha(third_image.pixel(3, 3)) == 64);

  // Still marked modified, and Save As still suggests the image's type.
  MainWindowTestAccess::activate_session(window, sessions_before);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  CHECK(suggested_save_as_name(window) == QStringLiteral("ui_pdf_images_mask-1.png"));

  // The tick is stored with the import and comes back in the next dialog.
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/pdfImagesAlphaAsMask")).toBool());
  auto seen_again = std::make_shared<bool>(false);
  auto second_step = std::make_shared<std::function<bool()>>();
  *second_step = [seen_again] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &seen_again] {
      // Hidden while Pages is chosen, ticked as it was left once Images is.
      CHECK(!ui.mask_check->isVisible());
      ui.images_radio->click();
      QApplication::processEvents();
      CHECK(ui.mask_check->isVisible() && ui.mask_check->isChecked());
      *seen_again = true;
      ui.dialog->reject();
    });
  };
  drive_modal_dialog(second_step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*seen_again);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 3);
}

// A PDF without images says so and imports nothing as images; its pages still import.
void ui_pdf_import_images_mode_says_when_there_are_none() {
  const std::string content = "1 0 0 rg 10 10 50 30 re f\n";
  const auto path = QStringLiteral("test-artifacts/ui_pdf_images_none.pdf");
  write_file(path, pdf_from_objects({
                       "<</Type/Catalog/Pages 2 0 R>>",
                       "<</Type/Pages/Kids[3 0 R]/Count 1>>",
                       "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 60]/Contents 4 0 R>>",
                       stream_object("", content),
                   }));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &clicked] {
      ui.images_radio->click();
      QApplication::processEvents();
      CHECK(ui.images->count() == 0);
      CHECK(!ui.import_button->isEnabled());
      CHECK(!ui.size_label->text().isEmpty());
      CHECK(!ui.thumbnails->isActive());
      ui.pages_radio->click();
      QApplication::processEvents();
      CHECK(ui.import_button->isEnabled());
      ui.import_button->click();
      *clicked = true;
    });
  };
  drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);
  // The page opened as before: one document that carries the file's path.
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  CHECK(QFileInfo(MainWindowTestAccess::active_session_path(window)).fileName() ==
        QStringLiteral("ui_pdf_images_none.pdf"));
}

// The reporter's file (GitHub issues 777 and 778): three Flate images, two behind soft
// masks, written by Illustrator 9 with a 4-bit predictor setting around 8-bit data.
void ui_pdf_local_stamp_images_open_as_documents_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  ensure_artifact_dir();
  // Under the name the reporter's file has, so the documents are Stamp-1 to Stamp-3.
  QDir().mkpath(QStringLiteral("test-artifacts/ui_pdf_stamp_images"));
  const auto path = QStringLiteral("test-artifacts/ui_pdf_stamp_images/Stamp.pdf");
  QFile::remove(path);
  CHECK(QFile::copy(QString::fromStdString(fixture_path.string()), path));

  const ImagesMaskSettingsGuard mask_settings;
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &clicked] {
      ui.images_radio->click();
      QApplication::processEvents();
      CHECK(ui.images->count() == 3);
      CHECK(ui.images->selectedItems().size() == 3);
      CHECK(process_events_until([&ui] { return !ui.thumbnails->isActive(); }, 30000));
      // The two portraits have soft masks: the checkerboard shows in their corners. The
      // texture is opaque and shows none.
      for (int row = 0; row < 2; ++row) {
        const QImage portrait =
            ui.images->item(row)->icon().pixmap(96, 96).toImage().convertToFormat(QImage::Format_ARGB32);
        CHECK(!portrait.isNull() && is_checkerboard_square(portrait.pixel(1, 1)));
      }
      const QImage texture =
          ui.images->item(2)->icon().pixmap(96, 96).toImage().convertToFormat(QImage::Format_ARGB32);
      CHECK(!texture.isNull() && !is_checkerboard_square(texture.pixel(1, 1)));
      save_widget_artifact("ui_pdf_stamp_images_dialog", *ui.dialog);
      ui.import_button->click();
      *clicked = true;
    });
  };
  drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 3);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 3) {
    return;
  }
  int transparent_documents = 0;
  for (std::size_t index = 0; index < 3U; ++index) {
    CHECK(MainWindowTestAccess::session_title(window, sessions_before + index) ==
          QStringLiteral("Stamp-%1").arg(index + 1));
    auto& document = MainWindowTestAccess::session_document(window, sessions_before + index);
    CHECK(document.layers().size() == 1U);
    const QImage image = patchy::ui::qimage_from_document(document, true).convertToFormat(QImage::Format_ARGB32);
    CHECK(image.save(QStringLiteral("test-artifacts/ui_pdf_stamp_images/Stamp-%1.png").arg(index + 1)));
    bool transparent = false;
    for (int y = 0; y < image.height() && !transparent; ++y) {
      for (int x = 0; x < image.width() && !transparent; ++x) {
        transparent = qAlpha(image.pixel(x, y)) != 255;
      }
    }
    transparent_documents += transparent ? 1 : 0;
    MainWindowTestAccess::activate_session(window, sessions_before + index);
    QApplication::processEvents();
    CHECK(suggested_save_as_name(window) == QStringLiteral("Stamp-%1.png").arg(index + 1));
  }
  // Two of the three carry a soft mask.
  CHECK(transparent_documents == 2);
  MainWindowTestAccess::activate_session(window, sessions_before);
  QApplication::processEvents();
  save_widget_artifact("ui_pdf_stamp_images_tabs", window);

  // The first portrait again with "Open image transparency as a layer mask": one opaque
  // layer with the whole photograph, the corners included, and the soft mask as its mask.
  auto mask_clicked = std::make_shared<bool>(false);
  auto mask_step = std::make_shared<std::function<bool()>>();
  *mask_step = [mask_clicked] {
    const auto ui = find_images_dialog();
    if (!ui.found()) {
      return false;
    }
    return run_dialog_step(*ui.dialog, [&ui, &mask_clicked] {
      ui.images_radio->click();
      QApplication::processEvents();
      CHECK(ui.images->count() == 3);
      ui.images->clearSelection();
      ui.images->item(0)->setSelected(true);
      ui.mask_check->setChecked(true);
      CHECK(process_events_until([&ui] { return !ui.thumbnails->isActive(); }, 30000));
      save_widget_artifact("ui_pdf_stamp_images_dialog_mask_option", *ui.dialog);
      ui.import_button->click();
      *mask_clicked = true;
    });
  };
  drive_modal_dialog(mask_step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*mask_clicked);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 4);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 4) {
    return;
  }
  const auto& masked = std::as_const(MainWindowTestAccess::session_document(window, sessions_before + 3));
  CHECK(masked.layers().size() == 1U);
  if (masked.layers().size() == 1U) {
    const auto& layer = masked.layers()[0];
    CHECK(layer.mask().has_value());
    CHECK(layer.pixels().format().channels == 3);
    // The same picture as the alpha result.
    const QImage with_alpha =
        patchy::ui::qimage_from_document(
            std::as_const(MainWindowTestAccess::session_document(window, sessions_before)), true)
            .convertToFormat(QImage::Format_ARGB32);
    const QImage with_mask = patchy::ui::qimage_from_document(masked, true).convertToFormat(QImage::Format_ARGB32);
    CHECK(with_mask.size() == with_alpha.size());
    bool same = with_mask.size() == with_alpha.size();
    for (int y = 0; same && y < with_mask.height(); ++y) {
      for (int x = 0; same && x < with_mask.width(); ++x) {
        const QRgb a = with_alpha.pixel(x, y);
        const QRgb m = with_mask.pixel(x, y);
        same = qAlpha(a) == qAlpha(m) && (qAlpha(a) == 0 || (std::abs(qRed(a) - qRed(m)) <= 1 &&
                                                              std::abs(qGreen(a) - qGreen(m)) <= 1 &&
                                                              std::abs(qBlue(a) - qBlue(m)) <= 1));
      }
    }
    CHECK(same);
  }
  QApplication::processEvents();
  save_widget_artifact("ui_pdf_stamp_images_mask_tab", window);
}

#endif  // PATCHY_HAVE_QT_PDF

}  // namespace

std::vector<patchy::test::TestCase> pdf_image_import_ui_tests() {
  return {
      // Reading a PDF's images goes through Patchy's own parser: these run in every build.
      {"ui_pdf_images_load_without_the_dialog", ui_pdf_images_load_without_the_dialog},
      {"ui_script_pdf_images_list_and_open", ui_script_pdf_images_list_and_open},
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_images_open_as_untitled_documents", ui_pdf_import_images_open_as_untitled_documents},
      {"ui_pdf_import_images_open_only_the_picked_ones", ui_pdf_import_images_open_only_the_picked_ones},
      {"ui_pdf_import_images_open_transparency_as_layer_mask",
       ui_pdf_import_images_open_transparency_as_layer_mask},
      {"ui_pdf_import_images_mode_says_when_there_are_none", ui_pdf_import_images_mode_says_when_there_are_none},
      {"ui_pdf_local_stamp_images_open_as_documents_if_available",
       ui_pdf_local_stamp_images_open_as_documents_if_available},
#endif
  };
}
