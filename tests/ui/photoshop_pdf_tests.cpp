// Photoshop layers in a PDF through the app's open path (docs/pdf-photoshop-layers.md): a PDF
// saved with "Preserve Photoshop Editing Capabilities" opens as its layered document, not in
// the PDF viewer or through Import PDF; Save routes to Save As with a .psd name; damaged layer
// data falls back to the page import with a note; a PDF of several pages and one without the
// data keep the viewer.
#include "core/document.hpp"
#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"
#include "ui/pdf_import.hpp"
#include "ui/qt_paths.hpp"
#include "local_psd_fixtures.hpp"
#include "photoshop_pdf_fixture.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QStatusBar>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;
namespace fixture = patchy::test::photoshop_pdf;

QString artifact_dir() {
  const auto dir = QStringLiteral("test-artifacts/photoshop-pdf");
  QDir().mkpath(dir);
  return dir;
}

QString write_file(const QString& name, const std::vector<std::uint8_t>& bytes) {
  const auto path = QDir(artifact_dir()).absoluteFilePath(name);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  return path;
}

int layer_count(const std::vector<patchy::Layer>& layers) {
  int count = 0;
  for (const auto& layer : layers) {
    count += 1 + layer_count(layer.children());
  }
  return count;
}

QWidget* pdf_viewer(patchy::ui::MainWindow& window) {
  return window.findChild<QWidget*>(QStringLiteral("pdfViewerWindow"));
}

// Open, as the user does it (the viewer is the default for a PDF), gives the layered
// document with the viewer on and with it off; no Import PDF dialog either way (one would
// park the test). File Info is the PDF's.
void ui_photoshop_pdf_opens_with_its_layers() {
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  for (const bool viewer_on : {true, false}) {
    patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), viewer_on);
    const auto name = viewer_on ? QStringLiteral("layers-viewer-on.pdf") : QStringLiteral("layers-viewer-off.pdf");
    const auto path = write_file(name, fixture::sample_pdf(8, 24));
    patchy::ui::MainWindow window;
    show_window(window);
    const auto sessions_before = MainWindowTestAccess::session_count(window);
    MainWindowTestAccess::open_document_path_as_user(window, path);
    QApplication::processEvents();
    CHECK(pdf_viewer(window) == nullptr);
    CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
    if (MainWindowTestAccess::session_count(window) != sessions_before + 1) {
      continue;
    }
    const auto& document = std::as_const(MainWindowTestAccess::document(window));
    CHECK(document.width() == 192 && document.height() == 144);
    CHECK(document.layers().size() == 3U);
    CHECK(layer_count(document.layers()) == 4);  // Background, the masked layer, Group > Inside
    CHECK(document.layers().back().name() == "Group");
    CHECK(document.layers().back().kind() == patchy::LayerKind::Group);
    CHECK(document.metadata().values.contains("pdf.layers"));
    CHECK(document.file_info().source_format == "PDF");
    CHECK(QFileInfo(MainWindowTestAccess::active_session_path(window)).fileName() == QFileInfo(path).fileName());
    auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(list != nullptr);
    if (list != nullptr) {
      CHECK(list->count() >= 3);
    }
    if (viewer_on) {
      if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
        panel->grab().save(QDir(artifact_dir()).absoluteFilePath(QStringLiteral("layers-panel.png")));
      }
      window.grab().save(QDir(artifact_dir()).absoluteFilePath(QStringLiteral("window.png")));
    }
    // Opening the same file again switches to the open document.
    MainWindowTestAccess::open_document_path_as_user(window, path);
    CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
    CHECK(pdf_viewer(window) == nullptr);
  }
}

// A PDF is a read-only source: Save on the layered document routes to Save As with a .psd
// name, and the PDF on disk keeps its bytes.
void ui_photoshop_pdf_save_routes_to_save_as_psd() {
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  const auto bytes = fixture::sample_pdf();
  const auto path = write_file(QStringLiteral("save-routing.pdf"), bytes);
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  CHECK(std::as_const(MainWindowTestAccess::document(window)).layers().size() == 3U);
  bool saw_dialog = false;
  QString default_name;
  when_dialog_visible(QStringLiteral("saveAsFileDialog"), [&](QDialog& shown) {
    saw_dialog = true;
    if (auto* dialog = qobject_cast<QFileDialog*>(&shown); dialog != nullptr) {
      const auto selected = dialog->selectedFiles();
      if (!selected.isEmpty()) {
        default_name = QFileInfo(selected.first()).fileName();
      }
    }
    shown.reject();
  });
  CHECK(!MainWindowTestAccess::save_document(window));
  CHECK(saw_dialog);
  CHECK(default_name == QStringLiteral("save-routing.psd"));
  QFile file(path);
  CHECK(file.open(QIODevice::ReadOnly));
  const auto on_disk = file.readAll();
  CHECK(on_disk.size() == static_cast<qsizetype>(bytes.size()));
  CHECK(std::equal(bytes.begin(), bytes.end(), on_disk.begin(), on_disk.end(),
                   [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); }));
}

// Layer data that says it has layers but cannot be read: the page is imported the way a PDF
// always was, and the notes say why the layers are missing.
void ui_photoshop_pdf_with_damaged_layers_imports_the_page() {
  if (!patchy::ui::pdf_import_is_available()) {
    patchy::test::skip(patchy::test::SkipKind::feature, "this build has no PDF page import to fall back to");
  }
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfResolution"), 72);
  fixture::Spec spec;
  spec.layer_data = fixture::layer_blocks(patchy::test::layered_tiff::sample_layers(), 8);
  // Layer count 0x7FFF: far more records than the block holds.
  spec.layer_data[12] = 0x7F;
  spec.layer_data[13] = 0xFF;
  const auto path = write_file(QStringLiteral("damaged-layers.pdf"), fixture::pdf_file(spec));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  QApplication::processEvents();
  CHECK(pdf_viewer(window) == nullptr);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 1) {
    return;
  }
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  CHECK(document.width() == 8 && document.height() == 6);
  CHECK(!document.metadata().values.contains("pdf.layers"));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("could not be read")));
}

#if defined(PATCHY_HAVE_QT_PDF)
// What keeps the viewer: a PDF of several pages even when one carries Photoshop's data, a
// PDF without the data, and a flat document saved with the option on (no layer block).
void ui_photoshop_pdf_other_pdfs_keep_the_viewer() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  fixture::Spec two_pages;
  two_pages.layer_data = fixture::layer_blocks(patchy::test::layered_tiff::sample_layers(), 8);
  two_pages.pages = 2;
  fixture::Spec plain = two_pages;
  plain.pages = 1;
  plain.private_data = false;
  fixture::Spec flat;
  fixture::append_block(flat.layer_data, "FMsk", std::vector<std::uint8_t>(12, 0));
  const std::array<std::pair<QString, fixture::Spec>, 3> cases{{{QStringLiteral("two-pages.pdf"), two_pages},
                                                                {QStringLiteral("no-private-data.pdf"), plain},
                                                                {QStringLiteral("flat-document.pdf"), flat}}};
  for (const auto& [name, spec] : cases) {
    const auto path = write_file(name, fixture::pdf_file(spec));
    patchy::ui::MainWindow window;
    show_window(window);
    const auto sessions_before = MainWindowTestAccess::session_count(window);
    MainWindowTestAccess::open_document_path_as_user(window, path);
    const QPointer<QWidget> viewer(pdf_viewer(window));
    CHECK(viewer != nullptr);
    CHECK(MainWindowTestAccess::session_count(window) == sessions_before);
    if (viewer != nullptr) {
      viewer->close();
      CHECK(process_events_until([&viewer] { return viewer.isNull(); }));
    }
  }
}

// Import Notes names the file in quotes (GitHub issue 776). A page stamped a day after
// Photoshop's layer data still gets the "changed after Photoshop saved it" note; one stamped
// two seconds after it, as Photoshop's own saves are, gets none.
void ui_photoshop_pdf_import_notes_quote_the_file_name() {
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showPsdWarningsAndInfo"), true);
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  const auto pdf_with_page_date = [](const std::string& page_date) {
    fixture::Spec spec;
    spec.width = 8 * 24;
    spec.height = 6 * 24;
    spec.layer_data = fixture::layer_blocks(patchy::test::layered_tiff::sample_layers(24), 8);
    spec.page_date = page_date;  // the layer data keeps the fixture's date, D:20261206120000+09'00'
    return fixture::pdf_file(spec);
  };
  const auto changed = write_file(QStringLiteral("edited-later.pdf"), pdf_with_page_date("D:20261207120000+09'00'"));
  const auto same_save =
      write_file(QStringLiteral("saved-by-photoshop.pdf"), pdf_with_page_date("D:20261206120002+09'00'"));
  const auto changed_note = QStringLiteral("This PDF was changed after Photoshop saved it");
  patchy::ui::MainWindow window;
  show_window(window);
  // Opens `path` and returns the Import Notes box's text, empty when none came up; `capture`
  // saves the box as that artifact.
  const auto open_reading_notes = [&window](const QString& path, const std::string& capture) {
    QString shown;
    QTimer poll;
    poll.setInterval(20);
    QObject::connect(&poll, &QTimer::timeout, guarded([&shown, capture] {
      for (const auto* name : {"patchyCompatibilityReportDialog", "importNoticesMessageBox"}) {
        auto* dialog = find_top_level_dialog(QString::fromLatin1(name));
        if (dialog == nullptr || !dialog->isVisible()) {
          continue;
        }
        if (auto* box = qobject_cast<QMessageBox*>(dialog)) {
          shown = box->text();
          if (!capture.empty()) {
            save_widget_artifact(capture, *box);
          }
        }
        dialog->accept();
        return;
      }
    }));
    poll.start();
    MainWindowTestAccess::open_document_path_as_user(window, path);
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 300) {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    poll.stop();
    return shown;
  };
  const auto session_notes = [&window] {
    return MainWindowTestAccess::active_session_import_notes(window).join(QLatin1Char('\n'));
  };
  const auto changed_notes = open_reading_notes(changed, "ui_photoshop_pdf_import_notes");
  CHECK(changed_notes.startsWith(QStringLiteral("'edited-later.pdf' opened with notes:")));
  CHECK(changed_notes.contains(changed_note));
  CHECK(session_notes().contains(changed_note));
  const auto same_notes = open_reading_notes(same_save, {});
  CHECK(!same_notes.contains(changed_note));
  CHECK(QFileInfo(MainWindowTestAccess::active_session_path(window)).fileName() ==
        QStringLiteral("saved-by-photoshop.pdf"));
  CHECK(!session_notes().contains(changed_note));
}
#endif

// Photoshop 2027's own file: its seven layers, with text, an adjustment, a Smart Object and
// a drop shadow, in the Layers panel.
void ui_photoshop_pdf_photoshop_file_opens_if_available() {
  const auto source = patchy::test::local_fixtures_root() / "pdf" / "photoshop-editable" / "rgb8-editable.pdf";
  patchy::test::skip_unless_exists(source);
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path_as_user(window, patchy::ui::to_qstring(source));
  QApplication::processEvents();
  CHECK(pdf_viewer(window) == nullptr);
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  // Tall enough for the Layers panel to list all seven.
  window.resize(1180, 1000);
  QApplication::processEvents();
  save_widget_artifact("ui_photoshop_pdf_opened_document", window);
  if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
    save_widget_artifact("ui_photoshop_pdf_opened_layers_panel", *panel);
  }
  CHECK(document.width() == 320 && document.height() == 220);
  // Bottom to top, as Photoshop lists them from the bottom.
  const std::array<std::string_view, 7> names{"Background",             "Red block multiply 70", "Masked blue",
                                              "Green with drop shadow", "Smart yellow",          "Hello PDF",
                                              "Hue Sat +40 +20"};
  CHECK(document.layers().size() == names.size());
  if (document.layers().size() == names.size()) {
    for (std::size_t index = 0; index < names.size(); ++index) {
      if (document.layers()[index].name() != names[index]) {
        std::cerr << "layer " << index << " is '" << document.layers()[index].name() << "' (kind "
                  << static_cast<int>(document.layers()[index].kind()) << ")" << std::endl;
      }
      CHECK(document.layers()[index].name() == names[index]);
    }
    CHECK(document.layers()[1].blend_mode() == patchy::BlendMode::Multiply);
    CHECK(document.layers()[2].mask().has_value());
    CHECK(!document.layers()[3].layer_style().drop_shadows.empty());
  }
}

}  // namespace

std::vector<patchy::test::TestCase> photoshop_pdf_ui_tests() {
  return {
      {"ui_photoshop_pdf_opens_with_its_layers", ui_photoshop_pdf_opens_with_its_layers},
      {"ui_photoshop_pdf_save_routes_to_save_as_psd", ui_photoshop_pdf_save_routes_to_save_as_psd},
      {"ui_photoshop_pdf_with_damaged_layers_imports_the_page", ui_photoshop_pdf_with_damaged_layers_imports_the_page},
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_photoshop_pdf_other_pdfs_keep_the_viewer", ui_photoshop_pdf_other_pdfs_keep_the_viewer},
      {"ui_photoshop_pdf_import_notes_quote_the_file_name", ui_photoshop_pdf_import_notes_quote_the_file_name},
#endif
      {"ui_photoshop_pdf_photoshop_file_opens_if_available", ui_photoshop_pdf_photoshop_file_opens_if_available},
  };
}
