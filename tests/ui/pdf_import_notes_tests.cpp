// What Import PDF says after an import (#849) and how its page list draws the pages (#852):
// lines that only restate a choice made in the dialog stay in the status bar and out of the
// Import Notes box, which keeps what the user could not know and offers "Don't show this
// again"; the forced data-loss warning offers no such check. The page thumbnails show on white
// or over the transparency checkerboard as "White page background" says, redrawn without a
// second render. The PDFs are built here.

#include "import_print_resolution_test_support.hpp"
#include "psd/psd_binary.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

using patchy::test::ui::ensure_artifact_dir;
using patchy::test::ui::find_top_level_dialog;
using patchy::test::ui::SettingsValueRestorer;
using patchy::test::ui::show_window;
using patchy::test::ui::when_dialog_visible;
using patchy::ui::MainWindowTestAccess;

const QString kNotesSetting = QStringLiteral("imports/showPsdWarningsAndInfo");

// What the Import Notes box showed during one open, answered with OK (and its check ticked
// when `tick_dont_show`). `shot` names a capture of the box in test-artifacts.
struct NotesBoxWatch {
  bool seen{false};
  QString text;
  bool has_check{false};
  bool check_started_ticked{false};
  bool warning{false};
};

std::shared_ptr<NotesBoxWatch> watch_notes_box(QTimer& poller, bool tick_dont_show, const std::string& shot = {}) {
  auto watch = std::make_shared<NotesBoxWatch>();
  auto polls = std::make_shared<int>(0);
  QObject::connect(&poller, &QTimer::timeout, [&poller, watch, polls, tick_dont_show, shot] {
    if (++*polls > 3000) {
      poller.stop();
      return;
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || box->objectName() != QStringLiteral("importNoticesMessageBox") || !box->isVisible()) {
        continue;
      }
      watch->seen = true;
      watch->text = box->text();
      watch->warning = box->icon() == QMessageBox::Warning;
      if (auto* check = box->checkBox(); check != nullptr) {
        watch->has_check = check->objectName() == QStringLiteral("importNoticesDontShowCheck");
        watch->check_started_ticked = check->isChecked();
        if (!shot.empty()) {
          (void)patchy::test::ui::capture_widget_artifact(shot, *box);
        }
        check->setChecked(tick_dont_show);
      }
      box->accept();
      poller.stop();
      return;
    }
  });
  poller.start(10);
  return watch;
}

#if defined(PATCHY_HAVE_QT_PDF)

using patchy::test::ui::import_print_resolution_support::pdf_from_objects;

// Puts back the Import PDF settings a driven dialog saves.
struct PdfImportSettings {
  SettingsValueRestorer notes{kNotesSetting};
  SettingsValueRestorer mode{QStringLiteral("imports/pdfMode")};
  SettingsValueRestorer target{QStringLiteral("imports/pdfPagesTarget")};
  SettingsValueRestorer resolution{QStringLiteral("imports/pdfResolution")};
  SettingsValueRestorer annotations{QStringLiteral("imports/pdfAnnotations")};
  SettingsValueRestorer trim{QStringLiteral("imports/pdfTrimToContent")};
  SettingsValueRestorer white{QStringLiteral("imports/pdfWhiteBackground")};
  SettingsValueRestorer ocr{QStringLiteral("imports/pdfOcr")};
};

QString write_artifact_pdf(const QString& name, const QByteArray& bytes) {
  ensure_artifact_dir();
  const auto path = QStringLiteral("test-artifacts/") + name;
  QFile::remove(path);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  file.write(bytes);
  return path;
}

// Three letter-size pages of black Helvetica text with a wide empty margin, nothing else
// painted: PDFium renders the margins transparent.
QByteArray text_pages_pdf() {
  std::vector<std::string> objects{"<</Type/Catalog/Pages 2 0 R>>",
                                   "<</Type/Pages/Kids[3 0 R 5 0 R 7 0 R]/Count 3>>"};
  for (int page = 0; page < 3; ++page) {
    const int first = 3 + page * 2;
    std::string content = "BT /F1 16 Tf 20 TL 72 700 Td 0 0 0 rg (Page " + std::to_string(page + 1) + ") Tj T* T*";
    for (int line = 0; line < 24; ++line) {
      content += " (The quick brown fox jumps over the lazy dog, line " + std::to_string(line + 1) + ".) Tj T*";
    }
    content += " ET";
    objects.push_back("<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 9 0 R>>>>/Contents " +
                      std::to_string(first + 1) + " 0 R>>");
    objects.push_back("<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream");
  }
  objects.emplace_back("<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>");
  return pdf_from_objects(objects);
}

// One page 1210 x 10 pt: at 1200 ppi it is 20167 px wide, past the 20000 px a rendered page
// may have, so it is scaled down (and stays a thin strip, cheap to render).
QByteArray too_wide_page_pdf() {
  const std::string content = "0 0 1 rg 0 0 1210 10 re f";
  return pdf_from_objects({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 1210 10]/Contents 4 0 R>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
  });
}

struct DialogPick {
  QString mode{QStringLiteral("flatten")};
  QString target{QStringLiteral("documents")};
  QString resolution{QStringLiteral("72")};
  bool annotations{true};
  bool trim{false};
};

void pick_combo(QDialog& dialog, const char* name, const QString& data) {
  auto* combo = dialog.findChild<QComboBox*>(QLatin1String(name));
  CHECK(combo != nullptr);
  if (combo != nullptr) {
    const int row = combo->findData(data);
    CHECK(row >= 0);
    combo->setCurrentIndex(row);
  }
}

// Opens `path` through the Import PDF dialog with `pick`, every page selected.
void import_with(patchy::ui::MainWindow& window, const QString& path, const DialogPick& pick) {
  auto drove = std::make_shared<bool>(false);
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [pick, drove](QDialog& dialog) {
    pick_combo(dialog, "pdfImportModeCombo", pick.mode);
    pick_combo(dialog, "pdfImportPagesTargetCombo", pick.target);
    auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* pages = dialog.findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* annotations = dialog.findChild<QCheckBox*>(QStringLiteral("pdfImportAnnotationsCheck"));
    auto* trim = dialog.findChild<QCheckBox*>(QStringLiteral("pdfImportTrimCheck"));
    auto* ocr = dialog.findChild<QCheckBox*>(QStringLiteral("pdfImportOcrCheck"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    CHECK(resolution != nullptr && pages != nullptr && annotations != nullptr && trim != nullptr &&
          import_button != nullptr);
    if (resolution == nullptr || pages == nullptr || annotations == nullptr || trim == nullptr ||
        import_button == nullptr) {
      dialog.reject();
      return;
    }
    resolution->setCurrentText(pick.resolution);
    pages->selectAll();
    annotations->setChecked(pick.annotations);
    trim->setChecked(pick.trim);
    if (ocr != nullptr) {
      ocr->setChecked(false);
    }
    QApplication::processEvents();
    import_button->click();
    *drove = true;
  });
  MainWindowTestAccess::open_document_path(window, path);
  patchy::test::ui::process_events_for(500);
  CHECK(*drove);
}

// #849: a flattened import whose every note restates a choice made in the dialog shows no
// Import Notes box, with the preference on; the notes are all in the status bar.
void ui_pdf_import_notes_popup_leaves_out_restated_choices() {
  PdfImportSettings restore;
  patchy::ui::app_settings().setValue(kNotesSetting, true);
  const auto path = write_artifact_pdf(QStringLiteral("ui_pdf_import_notes_restated.pdf"), text_pages_pdf());
  struct Case {
    QString target;
    QString layout_note;
  };
  const std::array<Case, 2> cases{{
      {QStringLiteral("documents"), QStringLiteral("3 pages opened as separate documents.")},
      {QStringLiteral("layers"), QStringLiteral("3 pages imported as folders; only the first starts visible.")},
  }};
  for (const auto& test_case : cases) {
    patchy::ui::MainWindow window;
    show_window(window);
    QTimer poller;
    const auto box = watch_notes_box(poller, false);
    DialogPick pick;
    pick.target = test_case.target;
    pick.annotations = false;
    pick.trim = true;
    import_with(window, path, pick);
    poller.stop();
    CHECK(!box->seen);
    if (box->seen) {
      std::printf("  unexpected Import Notes box: %s\n", qPrintable(box->text));
    }
    const auto notes = MainWindowTestAccess::active_session_import_notes(window);
    CHECK(notes.contains(QStringLiteral("PDF content was rasterized at 72 ppi; text and vectors are pixels now.")));
    CHECK(notes.contains(test_case.layout_note));
    CHECK(notes.contains(QStringLiteral("Annotations were not drawn.")));
    CHECK(notes.contains(QStringLiteral("Pages were trimmed to their content.")));
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("rasterized")));
    // The box was not shown: the preference is still on.
    CHECK(patchy::ui::app_settings().value(kNotesSetting).toBool());
  }
}

// #849: a page scaled down because it was too large is news, so the box still opens, with that
// line and without the restated ones; its "Don't show this again" turns the preference off.
void ui_pdf_import_notes_popup_keeps_scaled_page_and_can_be_turned_off() {
  PdfImportSettings restore;
  patchy::ui::app_settings().setValue(kNotesSetting, true);
  const auto path = write_artifact_pdf(QStringLiteral("too-wide-page.pdf"), too_wide_page_pdf());
  patchy::ui::MainWindow window;
  show_window(window);
  QTimer poller;
  const auto box = watch_notes_box(poller, true, "ui_pdf_import_notes_scaled_page_box");
  DialogPick pick;
  pick.resolution = QStringLiteral("1200");
  import_with(window, path, pick);
  poller.stop();
  CHECK(box->seen);
  CHECK(!box->warning);
  CHECK(box->text.contains(QStringLiteral("was too large to render at 1200 ppi and was scaled down")));
  CHECK(!box->text.contains(QStringLiteral("rasterized")));
  CHECK(box->has_check);
  CHECK(!box->check_started_ticked);
  // The status bar keeps every line.
  const auto notes = MainWindowTestAccess::active_session_import_notes(window);
  CHECK(notes.contains(QStringLiteral("PDF content was rasterized at 1200 ppi; text and vectors are pixels now.")));
  // Ticked, then OK: the popup preference is off.
  CHECK(!patchy::ui::app_settings().value(kNotesSetting, true).toBool());
}

// #852: the page thumbnails show on white with White page background ticked and over the
// transparency checkerboard without it, and the toggle redraws them without a new render.
void ui_pdf_import_page_thumbnails_follow_white_page_background() {
  PdfImportSettings restore;
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfWhiteBackground"), true);
  const auto path = write_artifact_pdf(QStringLiteral("text-pages.pdf"), text_pages_pdf());
  patchy::ui::MainWindow window;
  show_window(window);

  constexpr int kPendingRole = Qt::UserRole + 1;
  const auto corner = [](const QListWidgetItem& item, QIcon::Mode mode) {
    const QImage image = item.icon().pixmap(QSize(96, 96), mode).toImage();
    return image.isNull() ? QColor() : image.pixelColor(1, 1);
  };
  auto done = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [done, corner] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* white = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportWhiteBackgroundCheck"));
    auto* timer = dialog->findChild<QTimer*>(QStringLiteral("pdfImportThumbnailTimer"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    if (pages == nullptr || white == nullptr || timer == nullptr || mode == nullptr) {
      return false;
    }
    for (int row = 0; row < pages->count(); ++row) {
      if (pages->item(row)->data(kPendingRole).toBool()) {
        return false;  // not rendered yet
      }
    }
    if (timer->isActive()) {
      return false;
    }
    CHECK(pages->count() == 3);
    // The report's choices: editable text, grayscale, the paper ticked.
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    white->setChecked(true);
    QApplication::processEvents();
    for (int row = 0; row < pages->count(); ++row) {
      CHECK(corner(*pages->item(row), QIcon::Normal) == QColor(Qt::white));
      CHECK(corner(*pages->item(row), QIcon::Selected) == QColor(Qt::white));  // never washed
    }
    (void)patchy::test::ui::capture_widget_artifact("ui_pdf_import_page_thumbnails_white", *dialog);
    white->setChecked(false);
    QApplication::processEvents();
    // Redrawn from the pages already rendered: nothing pending, the timer still idle.
    CHECK(!timer->isActive());
    const std::array<QColor, 2> squares{patchy::ui::checkerboard_dark_square(),
                                        patchy::ui::checkerboard_light_square()};
    for (int row = 0; row < pages->count(); ++row) {
      CHECK(!pages->item(row)->data(kPendingRole).toBool());
      const QColor backdrop = corner(*pages->item(row), QIcon::Normal);
      CHECK(backdrop == squares[0] || backdrop == squares[1]);
    }
    (void)patchy::test::ui::capture_widget_artifact("ui_pdf_import_page_thumbnails_checkerboard", *dialog);
    white->setChecked(true);
    QApplication::processEvents();
    CHECK(corner(*pages->item(0), QIcon::Normal) == QColor(Qt::white));
    *done = true;
    dialog->reject();
    return true;
  };
  patchy::test::ui::import_print_resolution_support::drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*done);
}

#endif  // PATCHY_HAVE_QT_PDF

// #849: the data-loss warning that shows with the preference off (a 16-bit source opened as
// 8-bit, issue 52) has no "Don't show this again": the preference does not govern it.
void ui_import_notes_forced_warning_has_no_dont_show_check() {
  ensure_artifact_dir();
  const auto path = QFileInfo(QStringLiteral("test-artifacts/ui_import_notes_forced_16_bit.psd")).absoluteFilePath();
  {
    // A 5 x 1 16-bit RGB flat file, the raw composite only.
    patchy::psd::BigEndianWriter writer;
    patchy::psd::write_header(writer, patchy::psd::Header{false, 3, 1, 5, 16, 3});
    writer.write_u32(0);
    writer.write_u32(0);
    writer.write_u32(0);
    writer.write_u16(0);
    constexpr std::array<std::uint16_t, 5> samples{0, 128, 256, 32768, 65535};
    for (int channel = 0; channel < 3; ++channel) {
      for (const auto sample : samples) {
        writer.write_u16(sample);
      }
    }
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const auto bytes = writer.bytes();
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
  }
  SettingsValueRestorer notes_setting(kNotesSetting);
  patchy::ui::app_settings().remove(kNotesSetting);
  patchy::ui::MainWindow window;
  show_window(window);
  QTimer poller;
  const auto box = watch_notes_box(poller, false);
  MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  poller.stop();
  CHECK(box->seen);
  CHECK(box->warning);
  CHECK(box->text.contains(QStringLiteral("16-bit")));
  CHECK(!box->has_check);
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_import_notes_ui_tests() {
  return {
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_notes_popup_leaves_out_restated_choices", ui_pdf_import_notes_popup_leaves_out_restated_choices},
      {"ui_pdf_import_notes_popup_keeps_scaled_page_and_can_be_turned_off",
       ui_pdf_import_notes_popup_keeps_scaled_page_and_can_be_turned_off},
      {"ui_pdf_import_page_thumbnails_follow_white_page_background",
       ui_pdf_import_page_thumbnails_follow_white_page_background},
#endif
      {"ui_import_notes_forced_warning_has_no_dont_show_check", ui_import_notes_forced_warning_has_no_dont_show_check},
  };
}
