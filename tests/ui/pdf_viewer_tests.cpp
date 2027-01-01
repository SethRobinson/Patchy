// The PDF viewer and its Print as Book (docs/pdf-viewer.md, docs/pdf-book-print.md).

#include "test_harness.hpp"
#include "ui_test_groups.hpp"

#if defined(PATCHY_HAVE_QT_PDF)

#include "color/color_management.hpp"
#include "core/book_imposition.hpp"
#include "core/layer_metadata.hpp"
#include "core/smart_object.hpp"
#include "core/layer.hpp"
#include "core/vector_shape.hpp"
#include "formats/illustrator_file.hpp"
#include "import_print_resolution_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "pdf_viewer_test_support.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "ui/app_settings.hpp"
#include "ui/app_style.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/pdf_book_print_dialog.hpp"
#include "ui/pdf_book_printer.hpp"
#include "ui/pdf_book_sheet_preview.hpp"
#include "ui/pdf_export.hpp"
#include "ui/pdf_image_import.hpp"
#include "ui/pdf_page_view.hpp"
#include "ui/pdf_text_search.hpp"
#include "ui/pdf_viewer_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/recent_file_list.hpp"
#include "ui/script_engine.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QAbstractItemView>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QUrl>
#include <QFontMetrics>
#include <QFile>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QFileInfo>
#include <QLineEdit>
#include <QLineF>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPointer>
#include <QPrinter>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOptionSpinBox>
#include <QTest>
#include <QTimer>
#include <QToolBar>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <cstdio>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using patchy::test::ui::drag_event_position;
using patchy::test::ui::find_top_level_dialog;
using patchy::test::ui::process_events_until;
using patchy::test::ui::SettingsValueRestorer;
using patchy::test::ui::show_window;
using patchy::test::ui::when_dialog_visible;
using patchy::test::ui::import_print_resolution_support::pdf_from_objects;
using patchy::ui::BookSheetView;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::PdfPageView;
using patchy::ui::PdfTextMatch;
using patchy::ui::PdfViewerWindow;

namespace {

constexpr double kPageWidth = 200.0;
constexpr double kPageHeight = 300.0;

// Page i is filled with gray 0.1 + 0.07 i, so a sample names the page, and has a black
// square at its top-left corner, so a sample shows which way up it is.
double page_gray(int page) {
  return 0.1 + 0.07 * page;
}

std::string number(double value) {
  return QString::number(value, 'f', 3).toStdString();
}

QByteArray numbered_pdf_bytes(int pages) {
  std::vector<std::string> objects;
  objects.emplace_back("<</Type/Catalog/Pages 2 0 R>>");
  std::string kids;
  for (int page = 0; page < pages; ++page) {
    kids += std::to_string(3 + 2 * page) + " 0 R ";
  }
  objects.push_back("<</Type/Pages/Kids[" + kids + "]/Count " + std::to_string(pages) + ">>");
  for (int page = 0; page < pages; ++page) {
    const std::string gray = number(page_gray(page));
    const std::string content = gray + " " + gray + " " + gray + " rg 0 0 " + number(kPageWidth) + " " +
                                number(kPageHeight) + " re f 0 0 0 rg 0 " + number(kPageHeight - 20.0) +
                                " 20 20 re f";
    objects.push_back("<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + number(kPageWidth) + " " + number(kPageHeight) +
                      "]/Contents " + std::to_string(4 + 2 * page) + " 0 R>>");
    objects.push_back("<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream");
  }
  return pdf_from_objects(objects);
}

// Pages of two 200 x 300 halves side by side, like a scanned booklet laid flat: halves[i] is
// {left, right}, each filled with page_gray(number), so a sample names the half.
QByteArray spread_pdf_bytes(const std::vector<std::pair<int, int>>& halves) {
  std::vector<std::string> objects;
  objects.emplace_back("<</Type/Catalog/Pages 2 0 R>>");
  std::string kids;
  for (std::size_t page = 0; page < halves.size(); ++page) {
    kids += std::to_string(3 + 2 * page) + " 0 R ";
  }
  objects.push_back("<</Type/Pages/Kids[" + kids + "]/Count " + std::to_string(halves.size()) + ">>");
  for (std::size_t page = 0; page < halves.size(); ++page) {
    const std::string left = number(page_gray(halves[page].first));
    const std::string right = number(page_gray(halves[page].second));
    const std::string content = left + " " + left + " " + left + " rg 0 0 " + number(kPageWidth) + " " +
                                number(kPageHeight) + " re f " + right + " " + right + " " + right + " rg " +
                                number(kPageWidth) + " 0 " + number(kPageWidth) + " " + number(kPageHeight) +
                                " re f";
    objects.push_back("<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + number(2 * kPageWidth) + " " +
                      number(kPageHeight) + "]/Contents " + std::to_string(4 + 2 * page) + " 0 R>>");
    objects.push_back("<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream");
  }
  return pdf_from_objects(objects);
}

// One 200 x 200 point page in four colours: red top left, green top right, blue bottom
// left, yellow bottom right.
QByteArray quadrant_pdf_bytes() {
  const std::string content =
      "1 0 0 rg 0 100 100 100 re f 0 1 0 rg 100 100 100 100 re f 0 0 1 rg 0 0 100 100 re f "
      "1 1 0 rg 100 0 100 100 re f";
  return pdf_from_objects({"<</Type/Catalog/Pages 2 0 R>>", "<</Type/Pages/Kids[3 0 R]/Count 1>>",
                           "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]/Contents 4 0 R>>",
                           "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content +
                               "\nendstream"});
}

QString write_file(const QString& path, const QByteArray& bytes) {
  QFile::remove(path);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  file.write(bytes);
  return path;
}

// The page a sample shows: -1 for white paper (a blank page or no page).
int page_at(const QImage& image, int x, int y) {
  const QColor color = image.pixelColor(x, y);
  if (color.red() > 245 && color.green() > 245 && color.blue() > 245) {
    return -1;
  }
  return static_cast<int>(std::lround((color.redF() - 0.1) / 0.07));
}

int dark_pixels(const QImage& image, const QRect& area) {
  int count = 0;
  for (int y = area.top(); y <= area.bottom(); ++y) {
    for (int x = area.left(); x <= area.right(); ++x) {
      if (qGray(image.pixel(x, y)) < 20) {
        ++count;
      }
    }
  }
  return count;
}

bool near_color(const QColor& color, int r, int g, int b) {
  return std::abs(color.red() - r) < 40 && std::abs(color.green() - g) < 40 && std::abs(color.blue() - b) < 40;
}

void wait_for_renders(PdfPageView& view) {
  CHECK(process_events_until([&view] { return !view.render_pending(); }, 15000));
}

void send_wheel(QWidget* target, int delta) {
  const QPointF position(target->width() / 2.0, target->height() / 2.0);
  QWheelEvent event(position, target->mapToGlobal(position), QPoint(), QPoint(0, delta), Qt::NoButton,
                    Qt::NoModifier, Qt::NoScrollPhase, false);
  QApplication::sendEvent(target, &event);
}

void ui_pdf_viewer_opens_pdf_files() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_open.pdf"), numbered_pdf_bytes(5));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);

  // Open goes to the viewer: no import dialog, no document.
  MainWindowTestAccess::open_document_path_as_user(window, path);
  auto* viewer = window.findChild<PdfViewerWindow*>();
  CHECK(viewer != nullptr);
  if (viewer == nullptr) {
    return;
  }
  CHECK(viewer->isVisible());
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before);
  CHECK(viewer->page_view()->page_count() == 5);
  CHECK(viewer->findChild<QPushButton*>(QStringLiteral("pdfViewerEditButton")) != nullptr);
  CHECK(viewer->findChild<QPushButton*>(QStringLiteral("pdfViewerPrintBookButton")) != nullptr);
  // Opening the same file again raises that viewer.
  MainWindowTestAccess::open_document_path_as_user(window, path);
  CHECK(window.findChildren<PdfViewerWindow*>().size() == 1);

  // Edit...: the Import PDF dialog starts with every page selected and the viewer's page
  // as the current row, in view; the chosen page opens for editing and the viewer closes.
  viewer->page_view()->go_to_page(2);
  CHECK(viewer->page_view()->current_page() == 2);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_dialog](QDialog& dialog) {
    saw_dialog = true;
    auto* pages = dialog.findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* target = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    CHECK(pages != nullptr && mode != nullptr && target != nullptr && resolution != nullptr &&
          import_button != nullptr);
    if (pages == nullptr || mode == nullptr || target == nullptr || resolution == nullptr ||
        import_button == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(pages->selectedItems().size() == 5);
    CHECK(pages->currentRow() == 2);
    if (auto* current = pages->item(2)) {
      CHECK(pages->viewport()->rect().intersects(pages->visualItemRect(current)));
    }
    // This test opens the viewer's page alone.
    pages->clearSelection();
    if (auto* current = pages->item(2)) {
      current->setSelected(true);
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("flatten"))));
    target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QStringLiteral("72"));
    import_button->click();
  });
  const QPointer<PdfViewerWindow> guard(viewer);
  viewer->edit_pages();
  CHECK(saw_dialog);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  CHECK(MainWindowTestAccess::document(window).width() == static_cast<int>(kPageWidth));
  CHECK(process_events_until([&guard] { return guard.isNull(); }));
  // The page read last is remembered for the next open.
  MainWindowTestAccess::open_document_path_as_user(window, path);
  viewer = window.findChild<PdfViewerWindow*>();
  CHECK(viewer != nullptr && viewer->page_view()->current_page() == 2);
  if (viewer != nullptr) {
    const QPointer<PdfViewerWindow> second(viewer);
    viewer->close();
    CHECK(process_events_until([&second] { return second.isNull(); }));
  }

  // Preferences can turn the viewer off: Open shows the Import PDF dialog again. (Another
  // file: the page imported above is open, and opening its file just switches to it.)
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  const QString other = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_off.pdf"), numbered_pdf_bytes(2));
  bool saw_import = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_import](QDialog& dialog) {
    saw_import = true;
    dialog.reject();
  });
  MainWindowTestAccess::open_document_path_as_user(window, other);
  CHECK(saw_import);
  CHECK(window.findChild<PdfViewerWindow*>() == nullptr);
}

// A PDF opens in its viewer with the Home screen still up behind it: the Home screen's
// Recent Files list shows that PDF as its first row, in view, whatever was typed in the
// filter and wherever the list was scrolled.
void ui_pdf_viewer_open_updates_home_recent_list() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  SettingsValueRestorer geometry_setting(QStringLiteral("pdfViewer/geometry"));
  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  SettingsValueRestorer open_dir_restorer(QStringLiteral("lastOpenDirectory"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  const auto absolute = [](const QString& path) { return QFileInfo(path).absoluteFilePath(); };
  const QString first = absolute(write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_recent_1.pdf"), numbered_pdf_bytes(2)));
  const QString second = absolute(write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_recent_2.pdf"), numbered_pdf_bytes(3)));
  const QString third = absolute(write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_recent_3.pdf"), numbered_pdf_bytes(2)));
  const QString image_path = absolute(QStringLiteral("test-artifacts/ui_pdf_viewer_recent.png"));
  QImage image(24, 16, QImage::Format_ARGB32);
  image.fill(QColor(30, 120, 200));
  CHECK(image.save(image_path));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{image_path, second});
    settings.sync();
  }

  patchy::ui::MainWindow window;
  patchy::test::ui::show_window_empty(window);
  auto* panel = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  auto* list = window.findChild<QListWidget*>(QStringLiteral("startPanelRecentList"));
  auto* recent_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  CHECK(panel != nullptr && list != nullptr && recent_menu != nullptr);
  const auto rows = [list] {
    QStringList paths;
    for (int row = 0; row < list->count(); ++row) {
      paths << list->item(row)->data(patchy::ui::kRecentPathRole).toString();
    }
    return paths;
  };
  // The Home screen list and File > Open Recent File both hold exactly `wanted`, newest first.
  const auto expect = [&](const char* step, const QStringList& wanted) {
    QApplication::processEvents();
    const auto menu_rows = patchy::test::ui::recent_menu_paths(*recent_menu);
    const bool matches = panel->isVisible() && rows() == wanted && menu_rows == wanted;
    if (!matches) {
      std::cerr << "recent lists after \"" << step << "\": panel " << rows().join(QStringLiteral(" | ")).toStdString()
                << "; menu " << menu_rows.join(QStringLiteral(" | ")).toStdString() << '\n';
    }
    CHECK(matches);
  };
  const auto click_row = [list](int row) {
    const auto center = list->visualItemRect(list->item(row)).center();
    patchy::test::ui::send_mouse(*list->viewport(), QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    patchy::test::ui::send_mouse(*list->viewport(), QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto close_viewers = [&window] {
    for (auto* open_viewer : window.findChildren<PdfViewerWindow*>()) {
      open_viewer->close();
    }
    CHECK(process_events_until([&window] { return window.findChildren<PdfViewerWindow*>().isEmpty(); }));
  };
  expect("start", {image_path, second});

  // A PDF not in the history: the viewer opens and the Home screen lists it first.
  MainWindowTestAccess::open_document_path_as_user(window, first);
  CHECK(window.findChildren<PdfViewerWindow*>().size() == 1);
  expect("viewer open", {first, image_path, second});
  close_viewers();
  expect("viewer closed", {first, image_path, second});

  // A PDF row of the Home screen list that is not the first.
  click_row(2);
  CHECK(window.findChildren<PdfViewerWindow*>().size() == 1);
  expect("row click", {second, first, image_path});

  // A PDF dropped on that viewer opens a viewer of its own.
  if (auto* viewer = window.findChild<PdfViewerWindow*>(); viewer != nullptr) {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(third)});
    const QPoint position = viewer->rect().center();
    QDragEnterEvent enter(drag_event_position(position), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewer, &enter);
    QDropEvent drop(QPointF(position), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewer, &drop);
    CHECK(process_events_until([&window] { return window.findChildren<PdfViewerWindow*>().size() == 2; }));
  }
  expect("drop on viewer", {third, second, first, image_path});
  close_viewers();
  expect("viewers closed", {third, second, first, image_path});

  // Opened while the main window is minimized (the viewer is in front), then restored.
  window.showMinimized();
  QApplication::processEvents();
  MainWindowTestAccess::open_document_path_as_user(window, first);
  close_viewers();
  window.showNormal();
  QApplication::processEvents();
  expect("minimized", {first, third, second, image_path});

  // Opened while the main window is hidden, then shown: the panel was only told of a
  // change while it was showing, and nothing repaired its rows afterwards.
  window.hide();
  QApplication::processEvents();
  MainWindowTestAccess::open_document_path_as_user(window, second);
  close_viewers();
  window.show();
  QApplication::processEvents();
  expect("hidden", {second, first, third, image_path});

  // A long list scrolled to its end: a PDF opened from there is the first row in view.
  QStringList many;
  for (int index = 0; index < 13; ++index) {
    const auto png = absolute(QStringLiteral("test-artifacts/ui_pdf_viewer_recent_%1.png").arg(index, 2, 10, QLatin1Char('0')));
    CHECK(image.save(png));
    many << png;
  }
  many << third;
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), many);
    settings.sync();
  }
  CHECK(process_events_until([&] { return rows() == many; }, 6000));
  auto* bar = list->verticalScrollBar();
  CHECK(bar->maximum() > 0);
  bar->setValue(bar->maximum());
  QApplication::processEvents();
  CHECK(bar->value() == bar->maximum());
  click_row(13);
  CHECK(window.findChildren<PdfViewerWindow*>().size() == 1);
  close_viewers();
  auto moved = many;
  moved.move(13, 0);
  expect("scrolled row", moved);
  (void)process_events_until([] { return false; }, 100);  // the refilled rows' layout
  CHECK(bar->value() == 0);
  CHECK(list->visualItemRect(list->item(0)).intersects(list->viewport()->rect()));

  // The panel stays up behind a viewer, so a filter typed to find a PDF used to stay too
  // and hide the next file, opened another way.
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("startPanelRecentFilterEdit"));
  CHECK(filter_edit != nullptr);
  filter_edit->setText(QStringLiteral("recent_3.pdf"));
  QApplication::processEvents();
  CHECK(list->count() == 1);
  click_row(0);
  CHECK(window.findChildren<PdfViewerWindow*>().size() == 1);
  CHECK(filter_edit->text().isEmpty());
  close_viewers();
  expect("filtered row", moved);
  filter_edit->setText(QStringLiteral("recent_3.pdf"));
  QApplication::processEvents();
  MainWindowTestAccess::open_document_path_as_user(window, first);
  close_viewers();
  moved.prepend(first);
  CHECK(filter_edit->text().isEmpty());
  expect("opened past a filter", moved);
}

// Files dropped on the viewer open as they would dropped on the main window: an image as a
// document, a PDF in a viewer of its own. The viewer stays open.
void ui_pdf_viewer_opens_dropped_files() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_drop_target.pdf"), numbered_pdf_bytes(2));
  const QString other = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_drop_other.pdf"), numbered_pdf_bytes(3));
  const QString image_path = QStringLiteral("test-artifacts/ui_pdf_viewer_drop.png");
  QImage image(24, 16, QImage::Format_ARGB32);
  image.fill(QColor(30, 120, 200));
  CHECK(image.save(image_path));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions = MainWindowTestAccess::session_count(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  auto* viewer = window.findChild<PdfViewerWindow*>();
  CHECK(viewer != nullptr && viewer->acceptDrops());
  if (viewer == nullptr) {
    return;
  }
  const QPointer<PdfViewerWindow> guard(viewer);
  const auto drop_on_viewer = [viewer](const QString& file) {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(QFileInfo(file).absoluteFilePath())});
    const QPoint position = viewer->rect().center();
    QDragEnterEvent enter(drag_event_position(position), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewer, &enter);
    CHECK(enter.isAccepted());
    QDropEvent drop(QPointF(position), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewer, &drop);
    CHECK(drop.isAccepted());
  };
  drop_on_viewer(image_path);
  CHECK(process_events_until([&window, sessions] { return MainWindowTestAccess::session_count(window) == sessions + 1; }));
  CHECK(MainWindowTestAccess::document(window).width() == 24);
  CHECK(!guard.isNull());
  drop_on_viewer(other);
  CHECK(process_events_until([&window] { return window.findChildren<PdfViewerWindow*>().size() == 2; }));
  CHECK(MainWindowTestAccess::session_count(window) == sessions + 1);
  for (auto* open_viewer : window.findChildren<PdfViewerWindow*>()) {
    open_viewer->close();
  }
  CHECK(process_events_until([&window] { return window.findChildren<PdfViewerWindow*>().isEmpty(); }));
}

void ui_pdf_viewer_spreads_and_page_turns() {
  SettingsValueRestorer pages_setting(QStringLiteral("pdfViewer/pages"));
  SettingsValueRestorer continuous_setting(QStringLiteral("pdfViewer/continuous"));
  SettingsValueRestorer direction_setting(QStringLiteral("pdfViewer/direction"));
  SettingsValueRestorer zoom_setting(QStringLiteral("pdfViewer/zoom"));
  SettingsValueRestorer geometry_setting(QStringLiteral("pdfViewer/geometry"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_spreads.pdf"), numbered_pdf_bytes(7));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = PdfViewerWindow::open(&window, path, {});
  CHECK(viewer != nullptr);
  if (viewer == nullptr) {
    return;
  }
  viewer->resize(900, 700);
  viewer->show();
  QApplication::processEvents();
  auto* view = viewer->page_view();
  view->set_continuous(false);
  view->set_fit_mode(patchy::PageFitMode::WholePage);
  view->set_spread_mode(patchy::PageSpreadMode::TwoPagesCoverAlone);
  view->first_page();
  CHECK(view->current_pages() == std::vector<int>({0}));
  view->next_row();
  CHECK(view->current_pages() == std::vector<int>({1, 2}));
  // Right to left: the left arrow goes forward.
  view->set_reading_direction(patchy::PageReadingDirection::RightToLeft);
  QTest::keyClick(view, Qt::Key_Left);
  CHECK(view->current_pages() == std::vector<int>({3, 4}));
  QTest::keyClick(view, Qt::Key_Right);
  CHECK(view->current_pages() == std::vector<int>({1, 2}));
  view->set_reading_direction(patchy::PageReadingDirection::LeftToRight);
  // One notch of the wheel at the page edge turns the page; the next notch right after it
  // is the tail of the same gesture and turns nothing.
  send_wheel(view->viewport(), -120);
  CHECK(view->current_pages() == std::vector<int>({3, 4}));
  send_wheel(view->viewport(), -120);
  CHECK(view->current_pages() == std::vector<int>({3, 4}));
  QTest::keyClick(view, Qt::Key_End);
  CHECK(view->current_pages() == std::vector<int>({5, 6}));
  QTest::keyClick(view, Qt::Key_Home);
  CHECK(view->current_pages() == std::vector<int>({0}));
  // The toolbar's page field follows.
  auto* page_spin = viewer->findChild<QSpinBox*>(QStringLiteral("pdfViewerPageSpin"));
  CHECK(page_spin != nullptr && page_spin->value() == 1 && page_spin->maximum() == 7);
  if (page_spin != nullptr) {
    page_spin->setValue(6);
    CHECK(view->current_pages() == std::vector<int>({5, 6}));
  }
  wait_for_renders(*view);
  CHECK(view->cached_width_for_testing(5) > 0 && view->cached_width_for_testing(6) > 0);
  viewer->grab().save(QStringLiteral("test-artifacts/ui_pdf_viewer_spreads.png"));
  // The zoom and layout lists never elide an entry and show them all without scrolling.
  for (const auto* name : {"pdfViewerZoomCombo", "pdfViewerLayoutCombo"}) {
    auto* combo = viewer->findChild<QComboBox*>(QLatin1String(name));
    CHECK(combo != nullptr);
    if (combo == nullptr) {
      continue;
    }
    const QFontMetrics metrics(combo->view()->font());
    for (int index = 0; index < combo->count(); ++index) {
      CHECK(combo->view()->minimumWidth() >= metrics.horizontalAdvance(combo->itemText(index)) + 24);
    }
    CHECK(combo->view()->textElideMode() == Qt::ElideNone && combo->maxVisibleItems() >= combo->count());
    // Open, the list really is that wide.
    combo->showPopup();
    QApplication::processEvents();
    int widest = 0;
    for (int index = 0; index < combo->count(); ++index) {
      widest = std::max(widest, metrics.horizontalAdvance(combo->itemText(index)));
    }
    CHECK(combo->view()->viewport()->width() >= widest + 8);
    combo->view()->window()->grab().save(QStringLiteral("test-artifacts/") + QLatin1String(name) +
                                          QStringLiteral(".png"));
    combo->hidePopup();
  }
  // Thumbnail cells span the list, so each page is centred in it.
  auto* thumbnails = viewer->findChild<QListWidget*>(QStringLiteral("pdfViewerThumbnails"));
  CHECK(thumbnails != nullptr && thumbnails->count() == 7);
  if (thumbnails != nullptr && thumbnails->count() > 0) {
    const QRect cell = thumbnails->visualItemRect(thumbnails->item(0));
    CHECK(std::abs(cell.center().x() - thumbnails->viewport()->rect().center().x()) <= 2);
  }

  // Continuous: the wheel scrolls through the pages instead.
  view->set_continuous(true);
  view->set_spread_mode(patchy::PageSpreadMode::Single);
  view->set_fit_mode(patchy::PageFitMode::Width);
  view->first_page();
  QApplication::processEvents();
  const int before = view->verticalScrollBar()->value();
  send_wheel(view->viewport(), -120);
  CHECK(view->verticalScrollBar()->value() > before);
  CHECK(view->verticalScrollBar()->maximum() > 0);

  // Zoom steps and actual size.
  view->set_zoom_percent(100.0);
  CHECK(std::abs(view->zoom_percent() - 100.0) < 1e-6 && view->fit_mode() == patchy::PageFitMode::None);
  view->zoom_in();
  CHECK(std::abs(view->zoom_percent() - 125.0) < 1e-6);

  // Full screen hides the chrome; Esc brings it back.
  viewer->set_full_screen(true);
  CHECK(viewer->full_screen_mode() && !viewer->findChild<QToolBar*>(QStringLiteral("pdfViewerToolbar"))->isVisible());
  QTest::keyClick(view, Qt::Key_Escape);
  CHECK(!viewer->full_screen_mode() && viewer->findChild<QToolBar*>(QStringLiteral("pdfViewerToolbar"))->isVisible());

  // The viewer's keys beat the main window's application-wide hotkeys of the same keys
  // (Ctrl+0 is Fit on Screen there, Ctrl+W closes its document): with both bound, Qt would
  // find the key ambiguous and run neither.
  MainWindowTestAccess::create_document(window, 64, 64);
  const auto sessions = MainWindowTestAccess::session_count(window);
  viewer->activateWindow();
  CHECK(process_events_until([viewer] { return viewer->isActiveWindow(); }));
  view->set_zoom_percent(100.0);
  QTest::keyClick(view, Qt::Key_0, Qt::ControlModifier);
  CHECK(view->fit_mode() == patchy::PageFitMode::WholePage);
  QTest::keyClick(page_spin != nullptr ? static_cast<QWidget*>(page_spin) : view, Qt::Key_2, Qt::ControlModifier);
  CHECK(view->fit_mode() == patchy::PageFitMode::Width);
  const QPointer<PdfViewerWindow> guard(viewer);
  // A literal Ctrl+W: QKeySequence(QKeySequence::Close) is Ctrl+F4 on Windows.
  QTest::keyClick(view, Qt::Key_W, Qt::ControlModifier);
  CHECK(process_events_until([&guard] { return guard.isNull(); }));
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  if (!guard.isNull()) {
    viewer->close();
    process_events_until([&guard] { return guard.isNull(); });
  }
  // The layout choices persist.
  CHECK(patchy::ui::app_settings().value(QStringLiteral("pdfViewer/pages")).toString() == QStringLiteral("single"));
  CHECK(patchy::ui::app_settings().value(QStringLiteral("pdfViewer/continuous")).toBool());
}

// Ctrl+W, each of the platform's Close keys (Ctrl+F4 on Windows) and the key the user gave
// File > Close close the viewer they are typed in and leave the main window's documents
// alone. Typed in the main window, Ctrl+W still closes its document while a viewer is open.
void ui_pdf_viewer_close_keys_close_only_the_viewer() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer pages_setting(QStringLiteral("pdfViewer/pages"));
  SettingsValueRestorer continuous_setting(QStringLiteral("pdfViewer/continuous"));
  SettingsValueRestorer direction_setting(QStringLiteral("pdfViewer/direction"));
  SettingsValueRestorer zoom_setting(QStringLiteral("pdfViewer/zoom"));
  SettingsValueRestorer sidebar_setting(QStringLiteral("pdfViewer/sidebar"));
  SettingsValueRestorer geometry_setting(QStringLiteral("pdfViewer/geometry"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_close_keys.pdf"), numbered_pdf_bytes(2));
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 64, 64);
  MainWindowTestAccess::create_document(window, 48, 48);

  // The viewer as the user gets it (File > Open), active, or nullptr.
  const auto open_viewer = [&window, &path]() -> PdfViewerWindow* {
    MainWindowTestAccess::open_document_path_as_user(window, path);
    auto* viewer = window.findChild<PdfViewerWindow*>();
    CHECK(viewer != nullptr);
    if (viewer != nullptr) {
      CHECK(process_events_until([viewer] { return viewer->isActiveWindow(); }));
    }
    return viewer;
  };
  // Types `key` into `target` (the page area when null) of a fresh viewer. True when the
  // viewer then closed, or stayed open, as `closes` says, and the main window kept its
  // documents; otherwise says what happened. A viewer the key left open is closed again, so
  // each key starts from the same state.
  using KeyTarget = std::function<QWidget*(PdfViewerWindow&)>;
  const auto typed_in_viewer = [&window, &open_viewer](QKeyCombination key, bool closes, const KeyTarget& target = {}) {
    auto* viewer = open_viewer();
    if (viewer == nullptr) {
      return false;
    }
    const QPointer<PdfViewerWindow> guard(viewer);
    const auto sessions = MainWindowTestAccess::session_count(window);
    QWidget* widget = target ? target(*viewer) : viewer->page_view();
    CHECK(widget != nullptr);
    if (widget != nullptr) {
      QTest::keyClick(widget, key.key(), key.keyboardModifiers());
    }
    const bool closed = process_events_until([&guard] { return guard.isNull(); }, closes ? 3000 : 300);
    const auto sessions_after = MainWindowTestAccess::session_count(window);
    if (!guard.isNull()) {
      viewer->close();
      CHECK(process_events_until([&guard] { return guard.isNull(); }));
    }
    const bool as_expected = closed == closes && sessions_after == sessions;
    if (!as_expected) {
      std::cerr << QKeySequence(key).toString(QKeySequence::PortableText).toStdString()
                << " typed in the viewer: viewer " << (closed ? "closed" : "still open") << ", main window documents "
                << sessions << " -> " << sessions_after << '\n';
    }
    return as_expected;
  };
  const auto page_field = [](PdfViewerWindow& viewer) {
    return static_cast<QWidget*>(viewer.findChild<QSpinBox*>(QStringLiteral("pdfViewerPageSpin")));
  };

  // Ctrl+W, typed in the page area and in the toolbar's page field.
  const QKeyCombination ctrl_w(Qt::ControlModifier, Qt::Key_W);
  CHECK(typed_in_viewer(ctrl_w, true));
  CHECK(typed_in_viewer(ctrl_w, true, page_field));
  // Every Close key of the platform, not only its first.
  const auto platform_close_keys = QKeySequence::keyBindings(QKeySequence::Close);
  CHECK(!platform_close_keys.isEmpty());
#if defined(Q_OS_WIN)
  CHECK(platform_close_keys.contains(QKeySequence(Qt::CTRL | Qt::Key_F4)));
#endif
  for (const auto& key : platform_close_keys) {
    CHECK(typed_in_viewer(key[0], true));
  }

  // The main window focused, a viewer open: Ctrl+W closes the main window's document, and
  // the viewer stays.
  if (auto* viewer = open_viewer(); viewer != nullptr) {
    const QPointer<PdfViewerWindow> guard(viewer);
    const auto sessions = MainWindowTestAccess::session_count(window);
    window.activateWindow();
    CHECK(process_events_until([&window] { return window.isActiveWindow(); }));
    QTest::keyClick(MainWindowTestAccess::canvas(window), Qt::Key_W, Qt::ControlModifier);
    CHECK(process_events_until(
        [&window, sessions] { return MainWindowTestAccess::session_count(window) == sessions - 1; }, 1000));
    CHECK(!guard.isNull() && viewer->isVisible());
    if (!guard.isNull()) {
      viewer->close();
      CHECK(process_events_until([&guard] { return guard.isNull(); }));
    }
  }

  // File > Close moved to another key: that key closes the viewer too, and Ctrl+W still does.
  auto* file_close = window.findChild<QAction*>(QStringLiteral("fileCloseAction"));
  CHECK(file_close != nullptr);
  if (file_close == nullptr) {
    return;
  }
  file_close->setShortcuts({QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F9)});
  const QKeyCombination ctrl_alt_f9(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F9);
  CHECK(typed_in_viewer(ctrl_alt_f9, true));
  CHECK(typed_in_viewer(ctrl_alt_f9, true, page_field));
  CHECK(typed_in_viewer(ctrl_w, true));
  // A plain letter as the Close key closes from the page area, and is still a letter in a
  // text field of the viewer.
  file_close->setShortcuts({QKeySequence(Qt::Key_J)});
  CHECK(typed_in_viewer(QKeyCombination(Qt::Key_J), true));
  QString typed;
  const KeyTarget zoom_field = [&typed](PdfViewerWindow& viewer) -> QWidget* {
    auto* zoom = viewer.findChild<QComboBox*>(QStringLiteral("pdfViewerZoomCombo"));
    if (zoom == nullptr || zoom->lineEdit() == nullptr) {
      return nullptr;
    }
    zoom->lineEdit()->clear();
    QObject::connect(zoom->lineEdit(), &QLineEdit::textEdited, zoom, [&typed](const QString& text) { typed = text; });
    return zoom->lineEdit();
  };
  CHECK(typed_in_viewer(QKeyCombination(Qt::Key_J), false, zoom_field));
  CHECK(typed == QStringLiteral("j"));
  // A key of the viewer's own keeps its meaning there when File > Close is given the same key.
  file_close->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_0)});
  CHECK(typed_in_viewer(QKeyCombination(Qt::ControlModifier, Qt::Key_0), false));
}

// The view renders the visible part of a page zoomed past a whole-page image through Qt PDF's
// scaled clip rectangle, and turns the page itself. Both are pinned here: a clip must give
// the same pixels as that part of the whole page, and each quarter turn must show the right
// corner of the page at the top left.
void ui_pdf_viewer_detail_renders_match_the_page() {
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_quadrants.pdf"), quadrant_pdf_bytes());
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  QPdfDocumentRenderOptions options;
  options.setScaledSize(QSize(200, 200));
  options.setScaledClipRect(QRect(100, 0, 100, 100));
  const QImage top_right = document.render(0, QSize(100, 100), options);
  CHECK(near_color(top_right.pixelColor(50, 50), 0, 255, 0));
  options.setScaledClipRect(QRect(0, 100, 100, 100));
  const QImage bottom_left = document.render(0, QSize(100, 100), options);
  CHECK(near_color(bottom_left.pixelColor(50, 50), 0, 0, 255));

  SettingsValueRestorer zoom_setting(QStringLiteral("pdfViewer/zoom"));
  SettingsValueRestorer continuous_setting(QStringLiteral("pdfViewer/continuous"));
  SettingsValueRestorer geometry_setting(QStringLiteral("pdfViewer/geometry"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = PdfViewerWindow::open(&window, path, {});
  CHECK(viewer != nullptr);
  if (viewer == nullptr) {
    return;
  }
  viewer->resize(800, 600);
  viewer->show();
  QApplication::processEvents();
  auto* view = viewer->page_view();
  view->set_continuous(false);
  view->set_zoom_percent(1600.0);
  // Top left of the page, past the 16 px margin.
  const auto top_left_color = [view] {
    view->horizontalScrollBar()->setValue(0);
    view->verticalScrollBar()->setValue(0);
    QApplication::processEvents();
    wait_for_renders(*view);
    return view->viewport()->grab().toImage().pixelColor(60, 60);
  };
  CHECK(near_color(top_left_color(), 255, 0, 0));
  // The page is far past a whole-page image: the sharp render is a detail of it.
  CHECK(view->cached_width_for_testing(0) >= 3000);
  view->rotate_clockwise();  // a quarter turn clockwise brings bottom left to the top left
  CHECK(near_color(top_left_color(), 0, 0, 255));
  view->rotate_clockwise();
  CHECK(near_color(top_left_color(), 255, 255, 0));
  view->rotate_clockwise();
  CHECK(near_color(top_left_color(), 0, 255, 0));
  const QPointer<PdfViewerWindow> guard(viewer);
  viewer->close();
  CHECK(process_events_until([&guard] { return guard.isNull(); }));
}

void ui_pdf_book_print_imposes_sheets() {
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_book_pages.pdf"), numbered_pdf_bytes(6));
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  patchy::ui::PdfBookPrintOptions options;
  options.paper = QPageSize::Letter;
  options.marks = false;
  constexpr double kDpi = 36.0;  // a Letter sheet is 396 x 306
  const auto sizes = patchy::ui::book_pdf_page_sizes(document);
  const auto side = [&](int sheet, bool back) {
    const auto pages = patchy::ui::book_source_pages(options, sizes);
    const auto imposition = patchy::ui::book_imposition_for(options, pages);
    return patchy::ui::render_book_sheet_side(document, options, imposition, pages, sheet, back, kDpi);
  };
  // Booklet of 6 pages padded to 8: [blank|1][2|blank] and [6|3][4|5] (one-based).
  QImage image = side(0, false);
  CHECK(image.size() == QSize(396, 306));
  CHECK(page_at(image, 99, 153) == -1 && page_at(image, 297, 153) == 0);
  image = side(0, true);
  CHECK(page_at(image, 99, 153) == 1 && page_at(image, 297, 153) == -1);
  image = side(1, false);
  CHECK(page_at(image, 99, 153) == 5 && page_at(image, 297, 153) == 2);
  // The last page as the back cover: it shares the outside of sheet 1 with the cover.
  options.last_page_is_back_cover = true;
  image = side(0, false);
  CHECK(page_at(image, 99, 153) == 5 && page_at(image, 297, 153) == 0);
  // Backs for a long-edge printer are turned half way round.
  options.turn_backs = true;
  image = side(1, true);
  CHECK(page_at(image, 99, 153) == 4 && page_at(image, 297, 153) == 3);
  options.turn_backs = false;
  options.last_page_is_back_cover = false;
  // Right to left mirrors the sheet: the cover on the left half.
  options.right_to_left = true;
  image = side(0, false);
  CHECK(page_at(image, 99, 153) == 0 && page_at(image, 297, 153) == -1);
  options.right_to_left = false;
  // A page range prints only those pages.
  options.first_page = 2;
  options.last_page = 5;
  image = side(0, false);
  CHECK(page_at(image, 99, 153) == 5 && page_at(image, 297, 153) == 2);
  options.first_page = 0;
  options.last_page = -1;

  // The mini zine: four by two, top row upside down.
  options.style = patchy::BookPrintStyle::MiniZine;
  image = side(0, false);
  const int cell_w = 99;
  const int cell_h = 153;
  const auto centre = [&](int column, int row) { return page_at(image, column * cell_w + 49, row * cell_h + 76); };
  CHECK(centre(0, 0) == 4 && centre(1, 0) == 3 && centre(2, 0) == 2 && centre(3, 0) == 1);
  CHECK(centre(0, 1) == 5 && centre(1, 1) == -1 && centre(2, 1) == -1 && centre(3, 1) == 0);
  // The black corner square: bottom right of an upside-down panel, top left of an upright one.
  const QRect top_cell(0, 0, cell_w, cell_h);
  const QRect bottom_cell(0, cell_h, cell_w, cell_h);
  const auto upper_left = [](QRect cell) { return QRect(cell.topLeft(), cell.size() / 2); };
  const auto lower_right = [](QRect cell) {
    return QRect(cell.topLeft() + QPoint(cell.width() / 2, cell.height() / 2), cell.size() / 2);
  };
  CHECK(dark_pixels(image, lower_right(top_cell)) > 4 && dark_pixels(image, upper_left(top_cell)) == 0);
  CHECK(dark_pixels(image, upper_left(bottom_cell)) > 4 && dark_pixels(image, lower_right(bottom_cell)) == 0);

  // The steps name what the first sheet shows.
  options.style = patchy::BookPrintStyle::Booklet;
  const auto imposition = patchy::ui::book_imposition_for(options, patchy::ui::book_source_pages(options, sizes));
  const auto guide = patchy::ui::book_assembly_guide(options, imposition, patchy::ui::book_source_pages(options, sizes));
  CHECK(guide.steps.size() == 6U && guide.tips.size() == 4);
  CHECK(guide.steps[1].title == QStringLiteral("Check sheet 1"));
  const QString text = patchy::ui::book_assembly_text(guide);
  CHECK(text.contains(QStringLiteral("One side shows a blank page and page 1 side by side.")));
  // Staple the flat stack first, then fold it all at once.
  CHECK(text.indexOf(QStringLiteral("Staple along the centre line")) < text.indexOf(QStringLiteral("Fold in half, front cover outside")));

  // Page numbers: the book's own numbering under each page, none on the covers when asked.
  options.marks = false;
  options.page_numbers = patchy::ui::BookPageNumbers::SkipCovers;
  constexpr double kNumberDpi = 150.0;
  const auto number_ink = [&](int sheet, bool back, int x0, int x1) {
    const auto pages = patchy::ui::book_source_pages(options, sizes);
    const auto numbered = patchy::ui::book_imposition_for(options, pages);
    const QImage sheet_image =
        patchy::ui::render_book_sheet_side(document, options, numbered, pages, sheet, back, kNumberDpi);
    // The strip below the pages: a Letter half is 396 points across, a 200 x 300 page fits it by
    // height (the outer margin of 5 mm) and leaves the margin under it.
    const int top = static_cast<int>(std::lround((612.0 - 14.17) / 72.0 * kNumberDpi));
    return dark_pixels(sheet_image, QRect(x0, top, x1 - x0, sheet_image.height() - top - 1));
  };
  const int half = static_cast<int>(std::lround(396.0 / 72.0 * kNumberDpi));
  CHECK(number_ink(0, false, half, 2 * half - 1) == 0);  // the front cover
  CHECK(number_ink(0, true, 0, half - 1) > 0);           // page 2
  options.page_numbers = patchy::ui::BookPageNumbers::All;
  CHECK(number_ink(0, false, half, 2 * half - 1) > 0);
}

// A PDF of two-page spreads prints its halves as the book's pages: a booklet sheet holds two
// of them, not two whole spreads (four pages to a sheet).
void ui_pdf_book_print_splits_spreads() {
  // The outside of the cover first (back cover 7 beside front cover 0), then spreads 1-2 to 5-6.
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_book_spreads.pdf"),
                                  spread_pdf_bytes({{7, 0}, {1, 2}, {3, 4}, {5, 6}}));
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  const auto sizes = patchy::ui::book_pdf_page_sizes(document);
  patchy::ui::PdfBookPrintOptions options;
  options.paper = QPageSize::Letter;
  options.marks = false;
  constexpr double kDpi = 36.0;  // a Letter sheet is 396 x 306, a cell 198 x 306
  const auto side = [&](int sheet, bool back) {
    const auto pages = patchy::ui::book_source_pages(options, sizes);
    const auto imposition = patchy::ui::book_imposition_for(options, pages);
    return patchy::ui::render_book_sheet_side(document, options, imposition, pages, sheet, back, kDpi);
  };
  const auto cells = [](const QImage& image) { return std::make_pair(page_at(image, 99, 153), page_at(image, 297, 153)); };
  // Unsplit, each spread is one book page.
  CHECK(patchy::ui::book_source_pages(options, sizes).size() == 4U);
  // Split: 8 pages in file order, the cover's back half first.
  options.spreads = patchy::BookSpreads::Split;
  CHECK(patchy::ui::book_source_pages(options, sizes).size() == 8U);
  CHECK(cells(side(0, false)) == std::make_pair(6, 7));
  // Cover spread: front cover first, back cover last, so the booklet reads 0 to 7.
  options.spreads = patchy::BookSpreads::SplitCoverSpread;
  QImage image = side(0, false);
  image.save(QStringLiteral("test-artifacts/ui_pdf_book_spreads_front.png"));
  CHECK(cells(image) == std::make_pair(7, 0));
  CHECK(cells(side(0, true)) == std::make_pair(1, 6));
  CHECK(cells(side(1, false)) == std::make_pair(5, 2));
  CHECK(cells(side(1, true)) == std::make_pair(3, 4));
  // The check step names the halves.
  const auto pages = patchy::ui::book_source_pages(options, sizes);
  const QString text = patchy::ui::book_assembly_text(
      patchy::ui::book_assembly_guide(options, patchy::ui::book_imposition_for(options, pages), pages));
  CHECK(text.contains(QStringLiteral("the left half of page 1 and the right half of page 1")));
  // One spread short (6 pages padded to 8): the blanks go before the back cover, which stays
  // on the outside: 0 1 2 3 4 blank blank 7.
  options.last_page = 2;
  CHECK(cells(side(0, false)) == std::make_pair(7, 0));
  CHECK(cells(side(1, false)) == std::make_pair(-1, 2));

  // The dialog: wide pages get a hint, the cover spread locks "Keep the last page as the back
  // cover" on, and the user's own choice comes back after.
  SettingsValueRestorer back_cover_setting(QStringLiteral("pdfBookPrint/backCover"));
  patchy::ui::app_settings().setValue(QStringLiteral("pdfBookPrint/backCover"), false);
  patchy::ui::MainWindow window;
  show_window(window);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfBookPrintDialog"), [&saw_dialog](QDialog& dialog) {
    saw_dialog = true;
    auto* spreads = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintSpreadsCombo"));
    auto* summary = dialog.findChild<QLabel*>(QStringLiteral("pdfBookPrintSummaryLabel"));
    auto* back_cover = dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintBackCoverCheck"));
    auto* style = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintStyleCombo"));
    CHECK(spreads != nullptr && summary != nullptr && back_cover != nullptr && style != nullptr);
    if (spreads == nullptr || summary == nullptr || back_cover == nullptr || style == nullptr) {
      dialog.reject();
      return;
    }
    style->setCurrentIndex(std::max(0, style->findData(QStringLiteral("booklet"))));
    CHECK(spreads->currentData().toString() == QStringLiteral("none"));
    CHECK(summary->text().contains(QStringLiteral("Two-page spreads")));
    spreads->setCurrentIndex(spreads->findData(QStringLiteral("cover")));
    CHECK(summary->text().contains(QStringLiteral("8 page(s)")) && !summary->text().contains(QStringLiteral("Two-page")));
    CHECK(!back_cover->isEnabled() && back_cover->isChecked());
    dialog.grab().save(QStringLiteral("test-artifacts/ui_pdf_book_spreads_dialog.png"));
    spreads->setCurrentIndex(spreads->findData(QStringLiteral("split")));
    CHECK(back_cover->isEnabled() && !back_cover->isChecked());
    dialog.reject();
  });
  patchy::ui::run_pdf_book_print_dialog(&window, document, path, {});
  CHECK(saw_dialog);
}

void ui_pdf_book_print_writes_sheets_pdf() {
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_book_source.pdf"), numbered_pdf_bytes(6));
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  patchy::ui::PdfBookPrintOptions options;
  options.paper = QPageSize::Letter;
  options.dpi = 150;
  options.steps_page = true;
  const QString out = QStringLiteral("test-artifacts/ui_pdf_book_sheets.pdf");
  QFile::remove(out);
  int calls = 0;
  const auto result = patchy::ui::write_pdf_book(document, options, out, [&calls](int done, int count) {
    ++calls;
    return done <= count;
  });
  CHECK(result.ok && result.pages == 5 && calls == 5);
  QPdfDocument written;
  CHECK(written.load(out) == QPdfDocument::Error::None);
  CHECK(written.pageCount() == 5);
  const QSizeF sheet = written.pagePointSize(0);
  CHECK(std::abs(sheet.width() - 792.0) < 0.5 && std::abs(sheet.height() - 612.0) < 0.5);
  const QImage front = written.render(0, QSize(396, 306));
  CHECK(page_at(front, 297, 153) == 0);
  // Cancel keeps the file that was there.
  const auto size_before = QFileInfo(out).size();
  const auto cancelled = patchy::ui::write_pdf_book(document, options, out, [](int, int) { return false; });
  CHECK(cancelled.cancelled && !cancelled.ok && QFileInfo(out).size() == size_before);

  // A Unicode folder and name, both for the viewer's open and the book written from it.
  const auto directory = patchy::test::unicode_artifact_dir(u8"pdf-viewer");
  const auto unicode_source = patchy::ui::to_qstring(
      directory / patchy::test::unicode_path_piece(std::u8string(patchy::test::kUnicodeCombinedStem) + u8".pdf"));
  write_file(unicode_source, numbered_pdf_bytes(4));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = PdfViewerWindow::open(&window, unicode_source, {});
  CHECK(viewer != nullptr && viewer->page_view()->page_count() == 4);
  if (viewer != nullptr) {
    const auto unicode_out = patchy::ui::to_qstring(
        directory / patchy::test::unicode_path_piece(std::u8string(patchy::test::kUnicodePathStems[0]) + u8" book.pdf"));
    options.steps_page = false;
    options.dpi = 72;
    const auto unicode_result = patchy::ui::write_pdf_book(*viewer->document(), options, unicode_out);
    CHECK(unicode_result.ok && unicode_result.pages == 2 && QFileInfo::exists(unicode_out));
    const QPointer<PdfViewerWindow> guard(viewer);
    viewer->close();
    CHECK(process_events_until([&guard] { return guard.isNull(); }));
  }
}

void ui_pdf_book_print_dialog_follows_choices() {
  SettingsValueRestorer style_setting(QStringLiteral("pdfBookPrint/style"));
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_book_dialog.pdf"), numbered_pdf_bytes(6));
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  patchy::ui::MainWindow window;
  show_window(window);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfBookPrintDialog"), [&saw_dialog](QDialog& dialog) {
    saw_dialog = true;
    auto* style = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintStyleCombo"));
    auto* summary = dialog.findChild<QLabel*>(QStringLiteral("pdfBookPrintSummaryLabel"));
    auto* sheet = dialog.findChild<QSpinBox*>(QStringLiteral("pdfBookPrintSheetSpin"));
    auto* steps = dynamic_cast<patchy::ui::BookStepsView*>(
        dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintStepsView")));
    auto* front = dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintFrontPreview"));
    auto* back = dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintBackPreview"));
    CHECK(style != nullptr && summary != nullptr && sheet != nullptr && steps != nullptr && front != nullptr &&
          back != nullptr);
    if (style == nullptr || summary == nullptr || sheet == nullptr || steps == nullptr || front == nullptr ||
        back == nullptr) {
      dialog.reject();
      return;
    }
    style->setCurrentIndex(std::max(0, style->findData(QStringLiteral("booklet"))));
    CHECK(sheet->maximum() == 2);
    CHECK(process_events_until([front] { return front->property("bookPreviewReady").toBool(); }, 10000));
    CHECK(patchy::test::ui::pdf_viewer_support::steps_text(*steps).contains(QStringLiteral("Staple along the centre line")));
    patchy::test::ui::save_widget_artifact("ui_pdf_book_print_dialog", dialog);
    // The zine is one-sided: no second side to preview.
    style->setCurrentIndex(std::max(0, style->findData(QStringLiteral("zine"))));
    CHECK(sheet->maximum() == 1 && !back->isVisible());
    CHECK(summary->text().contains(QStringLiteral("2 blank page")));
    CHECK(patchy::test::ui::pdf_viewer_support::steps_text(*steps).contains(QStringLiteral("Cut the middle")));
    CHECK(dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintPageNumbersCombo")) != nullptr);
    dialog.reject();
  });
  patchy::ui::PdfBookPrintStart start;
  patchy::ui::run_pdf_book_print_dialog(&window, document, path, start);
  CHECK(saw_dialog);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("pdfBookPrint/style")).toString() == QStringLiteral("zine"));
}

}  // namespace

// --- Find (docs/pdf-viewer.md, "Find") ---

namespace patchy::test::ui::pdf_viewer_support {

// Pages of Helvetica text, one Tj per line (so PDFium sees the line breaks), WinAnsi encoded:
// write a character past ASCII as its octal escape. A page without lines has no text at all.
QByteArray text_pdf_bytes(const std::vector<std::vector<std::string>>& pages, double width, double height,
                          double font_size, double left, double top_margin) {
  std::vector<std::string> objects;
  objects.emplace_back("<</Type/Catalog/Pages 2 0 R>>");
  std::string kids;
  for (std::size_t page = 0; page < pages.size(); ++page) {
    kids += std::to_string(4 + 2 * page) + " 0 R ";
  }
  objects.push_back("<</Type/Pages/Kids[" + kids + "]/Count " + std::to_string(pages.size()) + ">>");
  objects.emplace_back("<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>");
  for (std::size_t page = 0; page < pages.size(); ++page) {
    std::string content;
    if (!pages[page].empty()) {
      content = "BT /F1 " + number(font_size) + " Tf " + number(left) + " " + number(height - top_margin) + " Td " +
                number(font_size * 1.5) + " TL";
      for (std::size_t line = 0; line < pages[page].size(); ++line) {
        content += (line == 0 ? " (" : " T* (") + pages[page][line] + ") Tj";
      }
      content += " ET";
    } else {
      content = "0.8 0.8 0.8 rg 40 40 80 80 re f";
    }
    objects.push_back("<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + number(width) + " " + number(height) +
                      "]/Resources<</Font<</F1 3 0 R>>>>/Contents " + std::to_string(5 + 2 * page) + " 0 R>>");
    objects.push_back("<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream");
  }
  return pdf_from_objects(objects);
}

// Five pages. "fox" is on pages 1, 2 and 5 (seven times, three of them not lower case, one
// inside "foxes"); page 3 breaks words and a phrase across lines; page 4 has no text.
QByteArray find_fixture_pdf_bytes() {
  return text_pdf_bytes({
      {"The quick brown fox jumps", "over the lazy dog. Patchy", "opens PDF files."},
      {"A fox is quick. FOX and Fox", "foxes are not one fox."},
      {"This line ends with an exam-", "ple of a hyphenated word and", "a well-", "known phrase split",
       "across lines."},
      {},
      {"\\304rger and \\344rger", "The last fox."},
  });
}

// A six-page booklet of ordinary prose for the card's screenshot and for trying Find by hand
// (the same file is the desk's test file).
QByteArray find_sample_pdf_bytes() {
  const std::vector<std::vector<std::string>> pages = {
      {"A Short Guide to Layers", "",
       "Every picture in an editor is a stack of layers. A layer is a sheet of",
       "pixels, and the sheets are laid one over another like panes of glass.",
       "What you see on the canvas is the whole stack looked at from above.",
       "", "Layers let you change one part of a picture and leave the rest alone.",
       "Paint on a new layer and the photo under it is untouched. Hide the layer",
       "and the paint is gone; show it again and the paint is back. Nothing is",
       "lost until you flatten the stack.", "",
       "The Layers panel lists the stack from top to bottom. Click a row to make",
       "that layer the active one. The active layer is the one your tools change.",
       "Drag a row up or down to move its layer in the stack."},
      {"Opacity and Blending", "",
       "Each layer has an opacity. At 100 percent the layer hides what is under",
       "it. At 50 percent the layer below shows through, half and half. Opacity",
       "is the quickest way to soften an effect you have painted on its own layer.",
       "", "A blend mode decides how a layer mixes with the layers below. Normal",
       "simply covers them. Multiply darkens, like ink on paper. Screen lightens,",
       "like two slides projected on one wall. Try a few; the picture is never",
       "harmed, because the pixels of every layer stay as they were.", "",
       "Blend modes and opacity work together. A Multiply layer at low opacity",
       "is a gentle shadow. A Screen layer at low opacity is a soft glow."},
      {"Masks", "",
       "A mask hides part of a layer without erasing it. Paint black on the mask",
       "and that part of the layer disappears. Paint white and it returns. Gray",
       "hides it partly. The pixels are still there, behind the mask.", "",
       "Masks are how a sky from one photo is joined to the hills of another.",
       "Put the sky on a layer above the hills, add a mask, and paint black over",
       "everything that is not sky. A soft brush gives the join a soft edge.", "",
       "A masked layer can be changed at any time. Unmask a corner today, mask",
       "it again tomorrow. This way of working is called non-",
       "destructive editing, and it is the reason masks matter so much."},
      {"Adjustment Layers", "",
       "An adjustment layer holds no pixels of its own. It holds a change, such",
       "as more contrast or a warmer color, and applies that change to every",
       "layer below it. Delete the adjust-",
       "ment layer and the picture is exactly as it was before.", "",
       "Because an adjustment is a layer, it has opacity, a blend mode and a",
       "mask like any other layer. Paint on its mask to keep the change away",
       "from a face, or lower its opacity to make the change weaker.", "",
       "Stack several adjustment layers to build a look in steps: one for",
       "brightness, one for color, one for contrast. Each step can be switched",
       "off to see what it adds."},
      {"Groups", "",
       "A long stack is hard to read, so layers can be put in groups. A group is",
       "a folder in the Layers panel. Close the folder and its layers take one",
       "row. Open it to work on them again.", "",
       "A group can be moved, hidden, masked and faded as one thing. Give the",
       "group a mask and every layer inside is hidden by it. Lower the opacity",
       "of the group and the layers inside fade together.", "",
       "Name your groups after what they hold: Sky, Hills, Text. A stack with",
       "good names can be understood months later, by you or by someone else."},
      {"Saving Your Work", "",
       "Save the picture with its layers while you are still working on it. A",
       "layered file keeps every layer, mask, group and adjustment, so nothing",
       "has to be done twice.", "",
       "When the picture is finished, export a copy for the people who will see",
       "it. An exported JPEG or PNG is flat: one sheet, no layers. It is small",
       "and opens anywhere, but it cannot be taken apart again.", "",
       "Keep both files. The flat copy is the picture you share. The layered",
       "file is the picture you can still change, layer by layer."},
  };
  return text_pdf_bytes(pages, 612.0, 792.0, 12.0, 72.0, 84.0);
}

// Twelve A5 pages of prose for the sheet previews (three booklet sheets): every page has its own
// title, so a picture of a sheet names the pages on it, and small text only a zoom can show.
QByteArray book_sample_pdf_bytes() {
  const std::vector<std::vector<std::string>> chapters = {
      {"The Harbor at Dawn", "The first boats leave before the light. Their lamps slide", "over the water like slow stars."},
      {"Nets and Knots", "A good net is mended every evening. The old hands do it", "without looking, talking about the weather."},
      {"The Lighthouse", "Two hundred steps lead to the lamp. The keeper counts them", "aloud, up in the morning and down at night."},
      {"Fog", "On foggy days the bell rings every minute. Nobody on the", "quay notices it until it stops."},
      {"The Fish Market", "By seven the ice is out and the prices are chalked up. By", "nine only the gulls are still buying."},
      {"A Letter from the Island", "The mail boat comes on Tuesdays. A letter takes three days", "to cross a mile and a half of water."},
      {"Storm Season", "Shutters are painted in August and closed in October. In", "between, everyone watches the west."},
      {"The Boat Yard", "It smells of tar and cedar. A hull stands on its blocks for", "a whole winter and floats by May."},
      {"Low Tide", "When the water goes out the harbor shows its floor: chains,", "bottles, one shoe, and a very patient crab."},
      {"The Night Ferry", "Passengers sleep on the benches with their hats over their", "eyes. The engine hums the same note all night."},
      {"Charts", "The channel moves a little every year. The new chart is", "pinned over the old one, and the old one stays."},
      {"Home Again", "The lamps come back one by one. Someone on the quay counts", "them, and goes to bed when the number is right."},
  };
  std::vector<std::vector<std::string>> pages;
  for (std::size_t index = 0; index < chapters.size(); ++index) {
    std::vector<std::string> lines{std::to_string(index + 1) + ". " + chapters[index][0], ""};
    for (int paragraph = 0; paragraph < 6; ++paragraph) {
      lines.push_back(chapters[index][1]);
      lines.push_back(chapters[index][2]);
      lines.emplace_back();
    }
    pages.push_back(std::move(lines));
  }
  return text_pdf_bytes(pages, 419.5, 595.3, 11.0, 50.0, 80.0);
}

BookDialog book_dialog_parts(QDialog& dialog) {
  BookDialog parts;
  parts.style = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintStyleCombo"));
  parts.sheet = dialog.findChild<QSpinBox*>(QStringLiteral("pdfBookPrintSheetSpin"));
  parts.previous = dialog.findChild<QPushButton*>(QStringLiteral("pdfBookPrintPreviousSheetButton"));
  parts.next = dialog.findChild<QPushButton*>(QStringLiteral("pdfBookPrintNextSheetButton"));
  parts.steps = dynamic_cast<patchy::ui::BookStepsView*>(
      dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintStepsView")));
  parts.front = dynamic_cast<BookSheetView*>(dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintFrontPreview")));
  parts.back = dynamic_cast<BookSheetView*>(dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintBackPreview")));
  CHECK(parts.complete());
  return parts;
}

QString steps_text(const patchy::ui::BookStepsView& steps) {
  QStringList lines;
  for (const auto* card : steps.widget()->findChildren<QWidget*>(QStringLiteral("pdfBookPrintStepCard"))) {
    if (card->isVisibleTo(&steps)) {
      lines << card->accessibleName() << card->accessibleDescription();
    }
  }
  if (const auto* tips = steps.widget()->findChild<QWidget*>(QStringLiteral("pdfBookPrintStepTips"));
      tips != nullptr && tips->isVisibleTo(&steps)) {
    lines << tips->accessibleName() << tips->accessibleDescription();
  }
  return lines.join(QLatin1Char('\n'));
}

patchy::ui::PdfBookPrintOptions with_book_dialog(const QString& file, const QByteArray& bytes, const QString& style,
                                                 const std::function<void(QDialog&, const BookDialog&)>& drive,
                                                 const patchy::ui::PdfBookPrintStart& start,
                                                 const std::vector<std::pair<QString, QVariant>>& saved) {
  std::vector<std::unique_ptr<SettingsValueRestorer>> restorers;
  std::vector<std::pair<QString, QVariant>> values{
      {QStringLiteral("pdfBookPrint/style"), style},
      {QStringLiteral("pdfBookPrint/sheetsPerSignature"), 4},
      {QStringLiteral("pdfBookPrint/paper"), QStringLiteral("Letter")},
      {QStringLiteral("pdfBookPrint/backCover"), false},
      {QStringLiteral("pdfBookPrint/scaling"), QStringLiteral("fit")},
      {QStringLiteral("pdfBookPrint/outerMarginMm"), 5.0},
      {QStringLiteral("pdfBookPrint/spineMarginMm"), 0.0},
      {QStringLiteral("pdfBookPrint/creep"), true},
      {QStringLiteral("pdfBookPrint/paperThicknessMm"), 0.1},
      {QStringLiteral("pdfBookPrint/marks"), true},
      {QStringLiteral("pdfBookPrint/turnBacks"), false},
      {QStringLiteral("pdfBookPrint/manualDuplex"), false},
      {QStringLiteral("pdfBookPrint/reverseBacks"), false},
      {QStringLiteral("pdfBookPrint/dpi"), 300},
      {QStringLiteral("pdfBookPrint/stepsPage"), false},
      {QStringLiteral("pdfBookPrint/pageNumbers"), QStringLiteral("none")}};
  values.insert(values.end(), saved.begin(), saved.end());
  for (const auto& [key, value] : values) {
    restorers.push_back(std::make_unique<SettingsValueRestorer>(key));
    patchy::ui::app_settings().setValue(key, value);
  }
  const QString path = write_file(QStringLiteral("test-artifacts/") + file, bytes);
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  patchy::ui::MainWindow window;
  show_window(window);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfBookPrintDialog"), [&saw_dialog, &drive](QDialog& dialog) {
    saw_dialog = true;
    const BookDialog parts = book_dialog_parts(dialog);
    if (parts.complete()) {
      drive(dialog, parts);
    }
    dialog.reject();
  });
  patchy::ui::run_pdf_book_print_dialog(&window, document, path, start);
  CHECK(saw_dialog);
  return patchy::ui::load_pdf_book_print_options();
}

}  // namespace patchy::test::ui::pdf_viewer_support

namespace {

using patchy::test::ui::pdf_viewer_support::book_sample_pdf_bytes;
using patchy::test::ui::pdf_viewer_support::BookDialog;
using patchy::test::ui::pdf_viewer_support::find_fixture_pdf_bytes;
using patchy::test::ui::pdf_viewer_support::find_sample_pdf_bytes;
using patchy::test::ui::pdf_viewer_support::kTextPageHeight;
using patchy::test::ui::pdf_viewer_support::kTextPageWidth;
using patchy::test::ui::pdf_viewer_support::steps_text;
using patchy::test::ui::pdf_viewer_support::text_pdf_bytes;
using patchy::test::ui::pdf_viewer_support::with_book_dialog;

// --- Print as Book: flipping through the sheets and zooming them (local-102) ---

bool shows_sheet(const BookSheetView& view, int sheet) {
  return view.property("bookPreviewReady").toBool() && view.property("bookPreviewSheet").toInt() == sheet;
}

bool wait_for_sheet(const BookDialog& parts, int sheet) {
  return process_events_until(
      [&] { return shows_sheet(*parts.front, sheet) && (!parts.back->isVisible() || shows_sheet(*parts.back, sheet)); },
      15000);
}

// The pages drawn on the left and right halves of a two-page side, read off the screen.
std::pair<int, int> pages_on(BookSheetView& view) {
  const QImage image = view.grab().toImage();
  const QRectF sheet = view.displayed_image_rect();
  const auto at = [&](double fx) {
    return page_at(image, static_cast<int>(sheet.x() + sheet.width() * fx),
                   static_cast<int>(sheet.y() + sheet.height() * 0.5));
  };
  return {at(0.25), at(0.75)};
}

// The style the app has on Windows 11, whose number fields are built differently from the
// suite's: both buttons side by side, drawn as dots without the shared button style. Where
// there is no such style the suite's own stays.
class WindowsStyleScope {
 public:
  WindowsStyleScope() : active_(QStyleFactory::keys().contains(QStringLiteral("windows11"), Qt::CaseInsensitive)) {
    if (active_) {
      QApplication::setStyle(new patchy::ui::AppStyle(QStyleFactory::create(QStringLiteral("windows11"))));
    }
  }
  ~WindowsStyleScope() {
    if (active_) {
      QApplication::setStyle(new patchy::ui::AppStyle);
    }
  }
  WindowsStyleScope(const WindowsStyleScope&) = delete;
  WindowsStyleScope& operator=(const WindowsStyleScope&) = delete;

 private:
  bool active_{false};
};

void click_in_dialog(QDialog& dialog, QWidget& widget, QPoint position) {
  patchy::test::ui::click_widget_like_a_user(dialog, widget.mapTo(&dialog, position));
}

void click_in_dialog(QDialog& dialog, QWidget& widget) { click_in_dialog(dialog, widget, widget.rect().center()); }

// Twelve pages make three booklet sheets: [12|1][2|11], [10|3][4|9], [8|5][6|7] (one-based).
void ui_pdf_book_print_flips_through_sheets() {
  with_book_dialog(
      QStringLiteral("ui_pdf_book_flip.pdf"), numbered_pdf_bytes(12), QStringLiteral("booklet"),
      [](QDialog& dialog, const BookDialog& parts) {
        using Sides = std::pair<std::pair<int, int>, std::pair<int, int>>;
        const std::vector<Sides> sheets{{{11, 0}, {1, 10}}, {{9, 2}, {3, 8}}, {{7, 4}, {5, 6}}};
        const auto check_sheet = [&](int sheet) {
          CHECK(parts.sheet->value() == sheet);
          CHECK(wait_for_sheet(parts, sheet));
          CHECK(pages_on(*parts.front) == sheets[static_cast<std::size_t>(sheet - 1)].first);
          CHECK(pages_on(*parts.back) == sheets[static_cast<std::size_t>(sheet - 1)].second);
          CHECK(parts.previous->isEnabled() == (sheet > 1));
          CHECK(parts.next->isEnabled() == (sheet < 3));
        };
        CHECK(parts.sheet->maximum() == 3 && parts.sheet->suffix() == QStringLiteral(" of 3"));
        CHECK(parts.next->width() >= 28 && parts.next->height() >= 24);
        check_sheet(1);
        // The assembly steps keep their place while the sheets flip, on a screen too low for all of them.
        dialog.resize(1240, 720);
        QApplication::processEvents();
        auto* scroll = parts.steps->verticalScrollBar();
        CHECK(scroll->maximum() > 20);
        scroll->setValue(20);
        click_in_dialog(dialog, *parts.previous);  // disabled at the first sheet
        check_sheet(1);
        click_in_dialog(dialog, *parts.next);
        check_sheet(2);
        click_in_dialog(dialog, *parts.next);
        check_sheet(3);
        click_in_dialog(dialog, *parts.next);  // disabled at the last sheet
        check_sheet(3);
        click_in_dialog(dialog, *parts.previous);
        check_sheet(2);
        CHECK(scroll->value() == 20);

        // Page Up and Page Down from a preview or a check box, and in the Sheet field.
        const auto press = [&dialog](int key) {
          auto* focus = dialog.focusWidget();
          CHECK(focus != nullptr);
          if (focus != nullptr) {
            patchy::test::ui::send_key(*focus, key);
          }
        };
        parts.front->setFocus();
        press(Qt::Key_PageDown);
        check_sheet(3);
        dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintMarksCheck"))->setFocus();
        press(Qt::Key_PageUp);
        check_sheet(2);
        parts.sheet->setFocus();
        press(Qt::Key_PageUp);
        check_sheet(1);
        press(Qt::Key_PageDown);
        check_sheet(2);
        // Other fields, the lists and the steps keep those keys.
        auto* margin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("pdfBookPrintOuterMarginSpin"));
        margin->setFocus();
        press(Qt::Key_PageUp);
        CHECK(std::abs(margin->value() - 15.0) < 1e-9);
        press(Qt::Key_PageDown);
        CHECK(std::abs(margin->value() - 5.0) < 1e-9);
        scroll->setValue(0);
        parts.steps->setFocus();
        press(Qt::Key_PageDown);
        CHECK(scroll->value() > 0);
        check_sheet(2);

        // Fewer pages leave one sheet: the last sheet there is shows.
        parts.sheet->setValue(3);
        check_sheet(3);
        dialog.findChild<QSpinBox*>(QStringLiteral("pdfBookPrintLastPageSpin"))->setValue(4);
        CHECK(parts.sheet->value() == 1 && parts.sheet->maximum() == 1);
        CHECK(parts.sheet->suffix() == QStringLiteral(" of 1"));
        CHECK(!parts.previous->isEnabled() && !parts.next->isEnabled());
        CHECK(wait_for_sheet(parts, 1));
        CHECK(pages_on(*parts.front) == std::make_pair(3, 0) && pages_on(*parts.back) == std::make_pair(1, 2));

        // A one-sided style has no second side, zoom row included.
        dialog.findChild<QSpinBox*>(QStringLiteral("pdfBookPrintLastPageSpin"))->setValue(12);
        parts.style->setCurrentIndex(parts.style->findData(QStringLiteral("zine")));
        CHECK(!parts.back->isVisible());
        CHECK(!dialog.findChild<QPushButton*>(QStringLiteral("pdfBookPrintBackZoomIn"))->isVisible());
        CHECK(parts.sheet->maximum() == 2);
        const int one_side = parts.front->width();
        CHECK(wait_for_sheet(parts, 1));
        CHECK(process_events_until([&] { return parts.front->width() >= one_side && parts.front->width() > 600; }));
        click_in_dialog(dialog, *parts.next);
        CHECK(wait_for_sheet(parts, 2));
      });
}

// A picture of one sheet never shows while the field names another, however fast the sheets
// flip and the options change, and the dialog can close with a render in flight.
void ui_pdf_book_print_never_shows_a_stale_sheet() {
  with_book_dialog(QStringLiteral("ui_pdf_book_stale.pdf"), numbered_pdf_bytes(12), QStringLiteral("booklet"),
                   [](QDialog& dialog, const BookDialog& parts) {
                     const std::vector<int> booklet_right{0, 2, 4};
                     const auto check_shown = [&](const std::vector<int>& right_pages) {
                       if (parts.front->property("bookPreviewSheet").toInt() != 0) {
                         CHECK(pages_on(*parts.front).second ==
                               right_pages[static_cast<std::size_t>(parts.sheet->value() - 1)]);
                       }
                     };
                     CHECK(wait_for_sheet(parts, 1));
                     for (const int sheet : {2, 3, 1, 3, 2, 1, 2, 3}) {
                       parts.sheet->setValue(sheet);
                       check_shown(booklet_right);
                       QApplication::processEvents();
                       check_shown(booklet_right);
                     }
                     // Another style puts other pages on the same sheet number: cut and stack
                     // has pages 7, 9 and 11 on the right halves.
                     const std::vector<int> stack_right{6, 8, 10};
                     for (int round = 0; round < 6; ++round) {
                       const bool stack = round % 2 == 0;
                       parts.style->setCurrentIndex(
                           parts.style->findData(stack ? QStringLiteral("cut-stack") : QStringLiteral("booklet")));
                       for (int turn = 0; turn < 8; ++turn) {
                         check_shown(stack ? stack_right : booklet_right);
                         patchy::test::ui::process_events_for(5);
                       }
                     }
                     CHECK(wait_for_sheet(parts, 3));
                     check_shown(booklet_right);
                     // Leaves with renders waiting and one running.
                     parts.front->zoom_to(8.0);
                     parts.back->zoom_to(8.0);
                     patchy::test::ui::process_events_for(35);
                     parts.sheet->setValue(2);
                     dialog.reject();
                   });
  // And at any moment after the dialog shows.
  for (const int delay : {0, 5, 20, 40}) {
    with_book_dialog(QStringLiteral("ui_pdf_book_stale.pdf"), numbered_pdf_bytes(12), QStringLiteral("booklet"),
                     [delay](QDialog&, const BookDialog& parts) {
                       parts.sheet->setValue(2);
                       patchy::test::ui::process_events_for(delay);
                     });
  }
}

// Number fields take typing key by key: the Sheet field, and the one whose suffix counts.
void ui_pdf_book_print_sheet_field_takes_typing() {
  with_book_dialog(QStringLiteral("ui_pdf_book_typing.pdf"), numbered_pdf_bytes(48), QStringLiteral("booklet"),
                   [](QDialog& dialog, const BookDialog& parts) {
                     const auto type = [&dialog](QSpinBox& spin, const QString& digits,
                                                 const std::vector<std::pair<QString, int>>& after) {
                       spin.setFocus();
                       spin.selectAll();
                       for (qsizetype index = 0; index < digits.size(); ++index) {
                         QTest::keyClicks(dialog.focusWidget(), digits.mid(index, 1));
                         QApplication::processEvents();
                         CHECK(spin.text() == after[static_cast<std::size_t>(index)].first);
                         CHECK(spin.value() == after[static_cast<std::size_t>(index)].second);
                       }
                     };
                     CHECK(parts.sheet->maximum() == 12);
                     parts.sheet->setValue(3);
                     type(*parts.sheet, QStringLiteral("12"),
                          {{QStringLiteral("1 of 12"), 1}, {QStringLiteral("12 of 12"), 12}});
                     CHECK(wait_for_sheet(parts, 12));
                     type(*parts.sheet, QStringLiteral("7"), {{QStringLiteral("7 of 12"), 7}});
                     CHECK(wait_for_sheet(parts, 7));
                     parts.style->setCurrentIndex(parts.style->findData(QStringLiteral("signatures")));
                     auto* signature = dialog.findChild<QSpinBox*>(QStringLiteral("pdfBookPrintSignatureSheetsSpin"));
                     CHECK(signature != nullptr && signature->isVisible());
                     if (signature != nullptr) {
                       type(*signature, QStringLiteral("12"),
                            {{QStringLiteral("1 (4 page(s))"), 1}, {QStringLiteral("12 (48 page(s))"), 12}});
                     }
                   });
}

// The - and + of every number field are big enough to see and to hit, and a real click on
// each does its step, in both color schemes, in the suite's style and in Windows 11's.
void ui_pdf_book_print_spin_buttons_work() {
  patchy::test::ui::ColorSchemeRestorer restore_scheme;
  for (const auto& [windows_style, light] :
       std::vector<std::pair<bool, bool>>{{false, false}, {false, true}, {true, false}, {true, true}}) {
    std::optional<WindowsStyleScope> style;
    if (windows_style) {
      style.emplace();
    }
    patchy::test::ui::ColorSchemeRestorer::apply(light ? patchy::ui::ColorSchemePreference::Light
                                                       : patchy::ui::ColorSchemePreference::Dark);
    with_book_dialog(
        QStringLiteral("Harbor Stories.pdf"), book_sample_pdf_bytes(), QStringLiteral("signatures"),
        [light = light](QDialog& dialog, const BookDialog& parts) {
          const auto check_buttons = [&dialog](QAbstractSpinBox* spin, const std::function<double()>& value,
                                               double step) {
            CHECK(spin != nullptr && spin->isVisible());
            if (spin == nullptr) {
              return;
            }
            QStyleOptionSpinBox option;
            option.initFrom(spin);
            option.frame = spin->hasFrame();
            option.buttonSymbols = spin->buttonSymbols();
            option.stepEnabled = QAbstractSpinBox::StepUpEnabled | QAbstractSpinBox::StepDownEnabled;
            option.subControls = QStyle::SC_All;
            const QRect up = spin->style()->subControlRect(QStyle::CC_SpinBox, &option, QStyle::SC_SpinBoxUp, spin);
            const QRect down =
                spin->style()->subControlRect(QStyle::CC_SpinBox, &option, QStyle::SC_SpinBoxDown, spin);
            CHECK(up.width() >= 20 && up.height() >= 20 && down.width() >= 20 && down.height() >= 20);
            CHECK(!up.intersects(down) && spin->rect().contains(up) && spin->rect().contains(down));
            // The whole number and its unit show beside them: the drawn text is as wide as it is.
            const QString text = spin->findChild<QLineEdit*>()->text();
            spin->clearFocus();
            const QImage drawn = spin->grab(QRect(4, 6, std::min(up.left(), down.left()) - 6, spin->height() - 12)).toImage();
            const auto ink_width = [](const QImage& image) {
              const int field = qGray(image.pixel(0, 0));
              int first = image.width();
              int last = -1;
              for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                  if (std::abs(qGray(image.pixel(x, y)) - field) > 24) {
                    first = std::min(first, x);
                    last = std::max(last, x);
                  }
                }
              }
              return last - first + 1;
            };
            // The same text in a field with all the room it wants.
            QLineEdit roomy(text, &dialog);
            roomy.setFont(spin->font());
            roomy.resize(400, spin->height());
            const QImage free_text = roomy.grab(QRect(4, 6, 380, spin->height() - 12)).toImage();
            const int shown_ink = ink_width(drawn);
            const int whole_ink = ink_width(free_text);
            if (std::abs(shown_ink - whole_ink) > 1) {
              std::printf("[INFO] %s '%s': %d px of %d show\n", spin->objectName().toUtf8().constData(),
                          text.toUtf8().constData(), shown_ink, whole_ink);
            }
            CHECK(whole_ink > 3 && std::abs(shown_ink - whole_ink) <= 1);
            const double before = value();
            click_in_dialog(dialog, *spin, up.center());
            CHECK(std::abs(value() - (before + step)) < 1e-9);
            click_in_dialog(dialog, *spin, down.center());
            CHECK(std::abs(value() - before) < 1e-9);
          };
          const auto spin = [&dialog](const char* name) {
            return dialog.findChild<QSpinBox*>(QLatin1String(name));
          };
          const auto real = [&dialog](const char* name) {
            return dialog.findChild<QDoubleSpinBox*>(QLatin1String(name));
          };
          CHECK(wait_for_sheet(parts, 1));
          auto* last = spin("pdfBookPrintLastPageSpin");
          last->setValue(10);
          for (auto* field : {spin("pdfBookPrintSignatureSheetsSpin"), spin("pdfBookPrintFirstPageSpin"), last}) {
            check_buttons(field, [field] { return static_cast<double>(field->value()); }, 1.0);
          }
          for (const auto& [name, step] : std::vector<std::pair<const char*, double>>{
                   {"pdfBookPrintOuterMarginSpin", 1.0},
                   {"pdfBookPrintSpineMarginSpin", 1.0},
                   {"pdfBookPrintThicknessSpin", 0.01}}) {
            auto* field = real(name);
            check_buttons(field, [field] { return field->value(); }, step);
          }
          last->setValue(12);
          parts.style->setCurrentIndex(parts.style->findData(QStringLiteral("booklet")));
          parts.front->setFocus();
          parts.sheet->setValue(2);
          CHECK(wait_for_sheet(parts, 2));
          patchy::test::ui::save_widget_artifact(light ? "ui_pdf_book_print_sheet_2_light" : "ui_pdf_book_print_sheet_2",
                                                 dialog);
        });
  }
}

double mean_difference(const QImage& a, const QImage& b) {
  CHECK(a.size() == b.size());
  if (a.size() != b.size() || a.isNull()) {
    return 255.0;
  }
  double total = 0.0;
  for (int y = 0; y < a.height(); ++y) {
    for (int x = 0; x < a.width(); ++x) {
      total += std::abs(qGray(a.pixel(x, y)) - qGray(b.pixel(x, y)));
    }
  }
  return total / a.width() / a.height();
}

// What a drift of one pixel does to the picture in `area`: the measure for "drawn in the same
// place". PDFium puts every letter on a whole pixel, so two renders are never quite equal.
double one_pixel_drift(const QImage& image, const QRect& area) {
  const QImage here = image.copy(area);
  return std::min(mean_difference(here, image.copy(area.translated(1, 0))),
                  mean_difference(here, image.copy(area.translated(0, 1))));
}

// Zooming one side renders the visible part at the zoom's own size: the text is as sharp as a
// sheet rendered whole at that size, and no picture grows past the window's.
void ui_pdf_book_print_preview_zooms_and_pans() {
  const WindowsStyleScope style;
  const QByteArray bytes = book_sample_pdf_bytes();
  with_book_dialog(
      QStringLiteral("Harbor Stories.pdf"), bytes, QStringLiteral("booklet"),
      [](QDialog& dialog, const BookDialog& parts) {
        BookSheetView& front = *parts.front;
        const auto button = [&dialog](const char* name) {
          auto* found = dialog.findChild<QPushButton*>(QLatin1String(name));
          CHECK(found != nullptr);
          return found;
        };
        auto* zoom_in = button("pdfBookPrintFrontZoomIn");
        auto* zoom_out = button("pdfBookPrintFrontZoomOut");
        auto* fit = button("pdfBookPrintFrontZoomFit");
        if (zoom_in == nullptr || zoom_out == nullptr || fit == nullptr) {
          return;
        }
        patchy::test::ui::process_events_for(50);
        CHECK(wait_for_sheet(parts, 1));
        // Fit by default, rendered at the size it shows.
        CHECK(front.fit_mode() && parts.back->fit_mode() && fit->isChecked());
        CHECK(front.detail_image().isNull());
        CHECK(std::abs(front.whole_image().width() - front.displayed_image_rect().width()) <= 1.0);

        // The wheel zooms about the pointer, once the sheet fills its view; until then the sheet
        // stays centred.
        const QPoint pointer(front.width() / 3, front.height() / 2);
        const auto under_pointer = [&front, pointer] {
          return (QPointF(pointer) - front.displayed_image_rect().topLeft()) / front.zoom();
        };
        const double fit_zoom = front.zoom();
        for (int notch = 0; notch < 4 && !front.displayed_image_rect().contains(QRectF(front.rect())); ++notch) {
          patchy::test::ui::send_wheel(front, pointer, 120);
        }
        CHECK(front.displayed_image_rect().contains(QRectF(front.rect())));
        const QPointF before = under_pointer();
        for (int notch = 0; notch < 3; ++notch) {
          patchy::test::ui::send_wheel(front, pointer, 120);
        }
        CHECK(front.zoom() > fit_zoom * 1.5 && !front.fit_mode() && !fit->isChecked());
        CHECK(QLineF(before, under_pointer()).length() < 1.0);
        CHECK(parts.back->fit_mode());  // each side has its own zoom

        // The buttons, to 300%, on the front cover's title (the right half of the first side).
        while (front.zoom() < 2.99) {
          const double last = front.zoom();
          click_in_dialog(dialog, *zoom_in);
          CHECK(front.zoom() > last);
          if (front.zoom() <= last) {
            return;
          }
        }
        CHECK(std::abs(front.zoom() - 3.0) < 1e-6);
        const auto center_on = [&front](QPointF share) {
          auto state = front.view_state();
          const QSizeF sheet = QSizeF(front.sheet_size()) * front.zoom();
          state.pan = QPointF((0.5 - share.x()) * sheet.width(), (0.5 - share.y()) * sheet.height());
          front.set_view_state(state);
        };
        center_on(QPointF(0.72, 0.28));
        CHECK(wait_for_sheet(parts, 1));
        CHECK(!front.detail_image().isNull());
        const double window = static_cast<double>(front.width()) * front.height();
        const auto detail_pixels = [&front] {
          return static_cast<double>(front.detail_image().width()) * front.detail_image().height();
        };
        CHECK(detail_pixels() >= window && detail_pixels() <= window * 2.4);

        // What shows is the sheet rendered at this size, not a smaller picture enlarged.
        const auto reference_view = [&](double zoom) {
          QPdfDocument document;
          CHECK(document.load(QStringLiteral("test-artifacts/Harbor Stories.pdf")) == QPdfDocument::Error::None);
          patchy::ui::PdfBookPrintOptions options = patchy::ui::load_pdf_book_print_options();
          const auto pages = patchy::ui::book_source_pages(options, patchy::ui::book_pdf_page_sizes(document));
          const auto imposition = patchy::ui::book_imposition_for(options, pages);
          const double dpi = front.sheet_size().width() * zoom * 72.0 / patchy::ui::book_sheet_points(options).width();
          return patchy::ui::render_book_sheet_side(document, options, imposition, pages, 0, false, dpi);
        };
        const QImage whole = reference_view(3.0);
        const auto shown_rect = [&front] {
          return QRect(-front.displayed_image_rect().topLeft().toPoint(), front.size()).adjusted(8, 8, -8, -8);
        };
        const auto shown_part = [&shown_rect](const QImage& sheet) { return sheet.copy(shown_rect()); };
        const QImage screen = front.grab().toImage().copy(front.rect().adjusted(8, 8, -8, -8));
        const QImage sharp = shown_part(whole);
        const QImage enlarged = shown_part(reference_view(fit_zoom).scaled(whole.size(), Qt::IgnoreAspectRatio,
                                                                           Qt::SmoothTransformation));
        CHECK(dark_pixels(sharp, sharp.rect()) > 200);  // there is text in view
        const double against_sharp = mean_difference(screen, sharp);
        const double against_enlarged = mean_difference(screen, enlarged);
        const double drift = one_pixel_drift(whole, shown_rect());
        std::printf("[INFO] zoomed preview: mean difference %.3f to the sheet at 300%%, %.3f to the enlarged one, "
                    "%.3f for a pixel's drift\n",
                    against_sharp, against_enlarged, drift);
        CHECK(against_sharp < 0.5 * drift && against_enlarged > 5.0 * against_sharp);
        // A drag pans, then the part that came into view is sharp too.
        const QPointF corner = front.displayed_image_rect().topLeft();
        const QPoint start = front.rect().center();
        patchy::test::ui::drag(front, start, start + QPoint(60, -40));
        CHECK(QLineF(front.displayed_image_rect().topLeft(), corner + QPointF(60.0, -40.0)).length() < 1.5);
        CHECK(wait_for_sheet(parts, 1));
        CHECK(mean_difference(front.grab().toImage().copy(front.rect().adjusted(8, 8, -8, -8)), shown_part(whole)) <
              0.5 * one_pixel_drift(whole, shown_rect()));

        // A queue of pointer moves applies its newest only, and the release what was recorded.
        {
          patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(true);
          const auto restore =
              qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
          const QPointF from = front.displayed_image_rect().topLeft();
          patchy::test::ui::send_mouse(front, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
          const int coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing();
          for (int move = 1; move <= 30; ++move) {
            const QPoint at = start + QPoint(-2 * move, move);
            QMouseEvent event(QEvent::MouseMove, QPointF(at), QPointF(front.mapToGlobal(at)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&front, &event);
          }
          CHECK(patchy::ui::slider_drag_moves_coalesced_for_testing() - coalesced == 29);
          patchy::test::ui::send_mouse(front, QEvent::MouseButtonRelease, start + QPoint(-60, 30), Qt::LeftButton,
                                       Qt::NoButton);
          CHECK(QLineF(front.displayed_image_rect().topLeft(), from + QPointF(-60.0, 30.0)).length() < 1.5);
        }

        // Flipping keeps the zoom and the place, so sheets can be compared.
        const auto kept = front.view_state();
        click_in_dialog(dialog, *parts.next);
        CHECK(wait_for_sheet(parts, 2));
        CHECK(!front.view_state().fit && std::abs(front.view_state().zoom - kept.zoom) < 1e-9 &&
              front.view_state().pan == kept.pan);
        CHECK(!front.detail_image().isNull());

        // The farthest zoom renders no more than the window needs.
        front.zoom_to(16.0);
        CHECK(wait_for_sheet(parts, 2));
        CHECK(std::abs(front.zoom() - 16.0) < 1e-6);
        CHECK(!front.detail_image().isNull() && detail_pixels() <= window * 2.4);

        // Smaller, then back to fit: from the button and from a double-click.
        click_in_dialog(dialog, *zoom_out);
        CHECK(front.zoom() < 16.0);
        click_in_dialog(dialog, *fit);
        CHECK(front.fit_mode() && fit->isChecked() && std::abs(front.zoom() - fit_zoom) < 0.02);
        CHECK(wait_for_sheet(parts, 2));
        CHECK(front.detail_image().isNull());
        patchy::test::ui::send_double_click(front, front.rect().center());
        CHECK(!front.fit_mode());
        patchy::test::ui::send_double_click(front, front.rect().center());
        CHECK(front.fit_mode());

        // A larger dialog shows every step and gives the rest of its room to the previews, a small
        // one keeps the steps.
        const QSize usual = front.size();
        dialog.resize(dialog.size() + QSize(500, 260));
        CHECK(process_events_until([&] { return front.width() >= usual.width() + 200; }));
        CHECK(front.height() >= usual.height() + 120 && parts.steps->verticalScrollBar()->maximum() == 0);
        CHECK(wait_for_sheet(parts, 2));
        CHECK(std::abs(front.whole_image().width() - front.displayed_image_rect().width()) <= 1.0);
        patchy::test::ui::save_widget_artifact("ui_pdf_book_print_large", dialog);
        front.zoom_to(2.0);
        center_on(QPointF(0.7, 0.25));
        CHECK(wait_for_sheet(parts, 2));
        patchy::test::ui::save_widget_artifact("ui_pdf_book_print_zoomed", dialog);
        dialog.resize(dialog.minimumSizeHint());
        QApplication::processEvents();
        std::printf("[INFO] smallest dialog %d x %d, steps %d high\n", dialog.width(), dialog.height(),
                    parts.steps->height());
        CHECK(parts.steps->height() >= 120 && front.height() >= 200);
      });
}

// --- Print as Book: who turns the paper, and the printer check (local-102) ---

// The choice that replaced the "by hand" check box keeps its stored key, so what an earlier
// version saved still loads, and the controls and steps that depend on it follow.
void ui_pdf_book_print_two_sided_choice() {
  const QString key = QStringLiteral("pdfBookPrint/manualDuplex");
  {
    SettingsValueRestorer restore(key);
    for (const auto& [stored, by_hand] : std::vector<std::pair<QVariant, bool>>{
             {QVariant(true), true}, {QVariant(QStringLiteral("true")), true},
             {QVariant(false), false}, {QVariant(QStringLiteral("false")), false}}) {
      patchy::ui::app_settings().setValue(key, stored);
      CHECK(patchy::ui::load_pdf_book_print_options().manual_duplex == by_hand);
    }
    patchy::ui::app_settings().remove(key);
    CHECK(!patchy::ui::load_pdf_book_print_options().manual_duplex);
  }
  const WindowsStyleScope windows_style;
  for (const bool saved_by_hand : {false, true}) {
    const auto stored = with_book_dialog(
        QStringLiteral("Harbor Stories.pdf"), book_sample_pdf_bytes(), QStringLiteral("booklet"),
        [saved_by_hand](QDialog& dialog, const BookDialog& parts) {
          auto* choice = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintTwoSidedCombo"));
          auto* reverse = dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintReverseBacksCheck"));
          auto* turned = dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintTurnBacksCheck"));
          CHECK(choice != nullptr && reverse != nullptr && turned != nullptr);
          if (choice == nullptr || reverse == nullptr || turned == nullptr) {
            return;
          }
          const auto steps = [&parts] { return steps_text(*parts.steps); };
          const auto check_automatic = [&] {
            CHECK(choice->currentText() == QStringLiteral("Automatic (printer turns the paper)"));
            CHECK(choice->isEnabled() && turned->isEnabled() && !reverse->isEnabled());
            CHECK(steps().contains(QStringLiteral("on both sides")));
            CHECK(steps().contains(QStringLiteral("flip on the short edge")));
            // The steps call the controls by the names the dialog shows.
            CHECK(steps().contains(QStringLiteral("Set \"Two-sided printing\" to \"By hand\"")));
            CHECK(choice->itemText(1).startsWith(QStringLiteral("By hand")));
            CHECK(steps().contains(QStringLiteral("Turn on \"%1\"").arg(turned->text())));
          };
          const auto check_by_hand = [&] {
            CHECK(choice->currentText() == QStringLiteral("By hand (reload the stack)"));
            CHECK(choice->isEnabled() && turned->isEnabled() && reverse->isEnabled());
            CHECK(steps().contains(QStringLiteral("one side at a time")));
            CHECK(!steps().contains(QStringLiteral("short edge")));
          };
          if (saved_by_hand) {
            check_by_hand();
            CHECK(wait_for_sheet(parts, 1));
            patchy::test::ui::save_widget_artifact("ui_pdf_book_print_by_hand", dialog);
          } else {
            check_automatic();
          }
          // With the backs already turned, the advice is to turn that off, not on again.
          turned->setChecked(true);
          CHECK(steps().contains(QStringLiteral("Turn off \"%1\"").arg(turned->text())));
          CHECK(!steps().contains(QStringLiteral("Turn on \"%1\"").arg(turned->text())));
          turned->setChecked(false);
          // The other way, through the one-sided zine, where nobody turns anything.
          choice->setCurrentIndex(saved_by_hand ? 0 : 1);
          saved_by_hand ? check_automatic() : check_by_hand();
          parts.style->setCurrentIndex(parts.style->findData(QStringLiteral("zine")));
          CHECK(!choice->isEnabled() && !reverse->isEnabled() && !turned->isEnabled());
          CHECK(steps().contains(QStringLiteral("on one side only")));
          parts.style->setCurrentIndex(parts.style->findData(QStringLiteral("booklet")));
          saved_by_hand ? check_automatic() : check_by_hand();
        },
        {}, {{key, saved_by_hand}});
    CHECK(stored.manual_duplex == !saved_by_hand);
  }
}

patchy::ui::BookPrinterFacts printer_facts(const QString& name, bool two_sided,
                                           const std::vector<QPageSize::PageSizeId>& papers) {
  patchy::ui::BookPrinterFacts facts;
  facts.name = name;
  facts.duplex_modes = {QPrinter::DuplexNone};
  if (two_sided) {
    facts.duplex_modes << QPrinter::DuplexAuto << QPrinter::DuplexLongSide << QPrinter::DuplexShortSide;
  }
  for (const auto id : papers) {
    facts.page_sizes << QPageSize(id);
  }
  return facts;
}

// What to warn about, from a printer's own report as plain data.
void ui_pdf_book_print_checks_the_printer() {
  using patchy::ui::BookPrinterProblems;
  using patchy::ui::check_book_printer;
  const BookPrinterProblems none;
  const BookPrinterProblems one_sided{true, false};
  const BookPrinterProblems paper{false, true};
  const BookPrinterProblems both{true, true};
  const QString name = QStringLiteral("Printer");
  patchy::ui::PdfBookPrintOptions options;
  options.paper = QPageSize::A3;
  const auto office = printer_facts(name, true, {QPageSize::A4, QPageSize::A3});
  const auto photo = printer_facts(name, false, {QPageSize::A4, QPageSize::A3});
  CHECK(check_book_printer(office, options, true) == none);
  CHECK(check_book_printer(photo, options, true) == one_sided);
  CHECK(check_book_printer(printer_facts(name, true, {QPageSize::A4}), options, true) == paper);
  CHECK(check_book_printer(printer_facts(name, false, {QPageSize::A4}), options, true) == both);
  // By hand, or a one-sided style: nobody asks the printer to turn the paper.
  CHECK(check_book_printer(photo, options, false) == none);
  options.manual_duplex = true;
  CHECK(check_book_printer(photo, options, true) == none);
  CHECK(check_book_printer(printer_facts(name, false, {QPageSize::A4}), options, true) == paper);
  options.manual_duplex = false;
  // One of the two flips is enough: Patchy asks for the one it needs.
  auto long_only = photo;
  long_only.duplex_modes << QPrinter::DuplexLongSide;
  CHECK(check_book_printer(long_only, options, true) == none);

  // No guessing: a driver that did not answer, one that answered only in part, a PDF queue.
  CHECK(check_book_printer({}, options, true) == none);
  CHECK(check_book_printer(printer_facts(name, false, {}), options, true) == none);
  auto silent_about_sides = printer_facts(name, false, {QPageSize::A3});
  silent_about_sides.duplex_modes.clear();
  CHECK(check_book_printer(silent_about_sides, options, true) == none);
  auto pdf_queue = printer_facts(name, false, {QPageSize::A4});
  pdf_queue.no_paper = true;
  CHECK(check_book_printer(pdf_queue, options, true) == none);

  // The same sheet by another name, lying down, or rounded by the driver. B5 is not JIS B5.
  auto odd_names = printer_facts(name, true, {});
  odd_names.page_sizes = {QPageSize(QSizeF(420.2, 296.8), QPageSize::Millimeter, QStringLiteral("A3 (borderless)"))};
  CHECK(check_book_printer(odd_names, options, true) == none);
  options.paper = QPageSize::Tabloid;
  CHECK(check_book_printer(printer_facts(name, true, {QPageSize::Ledger}), options, true) == none);
  options.paper = QPageSize::B5;
  CHECK(check_book_printer(printer_facts(name, true, {QPageSize::JisB5}), options, true) == paper);

  // The two-sided setting that goes to the printer, whatever the print dialog came back with.
  using patchy::ui::book_printer_duplex;
  options = {};
  for (const auto chosen :
       {QPrinter::DuplexNone, QPrinter::DuplexAuto, QPrinter::DuplexLongSide, QPrinter::DuplexShortSide}) {
    options.manual_duplex = false;
    options.turn_backs = false;
    CHECK(book_printer_duplex(options, true, chosen) == QPrinter::DuplexShortSide);
    // A two-sided default would print first sides on both sides of the paper.
    CHECK(book_printer_duplex(options, false, chosen) == QPrinter::DuplexNone);
    // Backs already turned for the long edge: that flip stays, or they would be turned twice.
    options.turn_backs = true;
    CHECK(book_printer_duplex(options, true, chosen) ==
          (chosen == QPrinter::DuplexLongSide ? QPrinter::DuplexLongSide : QPrinter::DuplexShortSide));
    options.manual_duplex = true;
    CHECK(book_printer_duplex(options, true, chosen) == QPrinter::DuplexNone);
  }
}

// Print... with a printer that writes a file and reports what the test says: the message, its
// answers, and what each of them prints.
void ui_pdf_book_print_warns_before_printing() {
  const WindowsStyleScope windows_style;
  const QString output = QStringLiteral("test-artifacts/ui_pdf_book_printed.pdf");
  const auto photo = printer_facts(QStringLiteral("Photo Printer"), false, {QPageSize::A4, QPageSize::A3});
  const auto small = printer_facts(QStringLiteral("Office Printer"), true, {QPageSize::A4, QPageSize::Letter});
  const auto neither = printer_facts(QStringLiteral("Photo Printer"), false, {QPageSize::A4, QPageSize::Letter});
  // Pages on the left and right half of every printed side.
  using Sides = std::vector<std::pair<int, int>>;
  const auto printed = [&output] {
    Sides sides;
    QPdfDocument book;
    if (book.load(output) != QPdfDocument::Error::None) {
      return sides;
    }
    for (int page = 0; page < book.pageCount(); ++page) {
      const QSizeF size = book.pagePointSize(page);
      // A3 on its side, though the printer came back set to Letter, upright.
      CHECK(std::abs(size.width() - 1190.6) < 3.0 && std::abs(size.height() - 841.9) < 3.0);
      const QImage image = book.render(page, QSize(420, 297));
      sides.emplace_back(page_at(image, 105, 148), page_at(image, 315, 148));
    }
    return sides;
  };
  const Sides fronts{{-1, 0}, {5, 2}};
  const Sides backs{{1, -1}, {3, 4}};
  const Sides every_side{fronts[0], backs[0], fronts[1], backs[1]};

  enum class Answer { Cancel, Escape, Anyway, ByHand };
  struct Case {
    patchy::ui::BookPrinterFacts facts;
    Answer answer;
    QStringList says;
    QStringList leaves_out;
    Sides expected;
    const char* picture;
  };
  const QString no_duplex = QStringLiteral("Photo Printer reports that it cannot print on both sides by itself.");
  const QString no_a3 = QStringLiteral("does not list A3 as a sheet size.");
  const std::vector<Case> cases{
      {photo, Answer::Cancel, {no_duplex}, {no_a3}, {}, "ui_pdf_book_printer_one_sided"},
      {photo, Answer::Escape, {no_duplex}, {no_a3}, {}, nullptr},
      {photo, Answer::Anyway, {no_duplex}, {no_a3}, every_side, nullptr},
      {photo, Answer::ByHand, {no_duplex}, {no_a3}, fronts, nullptr},
      {small, Answer::Cancel, {no_a3}, {no_duplex}, {}, "ui_pdf_book_printer_paper"},
      {small, Answer::Anyway, {no_a3}, {no_duplex}, every_side, nullptr},
      {neither, Answer::Cancel, {no_a3, no_duplex}, {}, {}, "ui_pdf_book_printer_both"},
  };
  int picked = 0;
  std::size_t index = 0;
  patchy::ui::PdfBookPrintStart start;
  start.pick_printer = [&](QWidget*, QPrinter& printer, patchy::ui::BookPrinterFacts& facts) {
    ++picked;
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(output);
    printer.setPageSize(QPageSize(QPageSize::Letter));
    printer.setPageOrientation(QPageLayout::Portrait);
    facts = index < cases.size() ? cases[index].facts : printer_facts(QStringLiteral("Good Printer"), true, {QPageSize::A3});
    return true;
  };
  with_book_dialog(
      QStringLiteral("ui_pdf_book_printer.pdf"), numbered_pdf_bytes(6), QStringLiteral("booklet"),
      [&](QDialog& dialog, const BookDialog& parts) {
        auto* print = dialog.findChild<QPushButton*>(QStringLiteral("pdfBookPrintPrintButton"));
        auto* choice = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintTwoSidedCombo"));
        CHECK(print != nullptr && choice != nullptr);
        if (print == nullptr || choice == nullptr) {
          return;
        }
        for (; index < cases.size(); ++index) {
          const Case& expected = cases[index];
          choice->setCurrentIndex(0);
          QFile::remove(output);
          int messages = 0;
          int reloads = 0;
          when_dialog_visible(QStringLiteral("pdfBookPrintPrinterMessageBox"), [&](QDialog& shown) {
            ++messages;
            auto& box = dynamic_cast<QMessageBox&>(shown);
            for (const QString& text : expected.says) {
              CHECK(box.text().contains(text));
            }
            for (const QString& text : expected.leaves_out) {
              CHECK(!box.text().contains(text));
            }
            auto* by_hand = box.findChild<QPushButton*>(QStringLiteral("pdfBookPrintByHandButton"));
            auto* anyway = box.findChild<QPushButton*>(QStringLiteral("pdfBookPrintAnywayButton"));
            auto* cancel = box.button(QMessageBox::Cancel);
            CHECK(anyway != nullptr && cancel != nullptr);
            // By hand is offered only where it helps, and is then what Enter does.
            CHECK((by_hand != nullptr) == expected.says.contains(no_duplex));
            CHECK(box.defaultButton() == (by_hand != nullptr ? by_hand : cancel));
            // Nothing is on its way while the question is open.
            CHECK(!QFile::exists(output));
            if (expected.picture != nullptr) {
              patchy::test::ui::save_widget_artifact(expected.picture, box);
            }
            switch (expected.answer) {
              case Answer::Cancel:
                cancel->click();
                break;
              case Answer::Escape:
                box.reject();
                break;
              case Answer::Anyway:
                anyway->click();
                break;
              case Answer::ByHand:
                by_hand != nullptr ? by_hand->click() : cancel->click();
                break;
            }
          });
          if (expected.answer == Answer::ByHand) {
            when_dialog_visible(QStringLiteral("pdfBookPrintReloadMessageBox"), [&](QDialog& shown) {
              ++reloads;
              CHECK(printed() == fronts);
              // The dialog now shows by hand, with its steps.
              CHECK(choice->currentData().toBool());
              CHECK(steps_text(*parts.steps).contains(QStringLiteral("one side at a time")));
              auto& box = dynamic_cast<QMessageBox&>(shown);
              for (auto* button : box.buttons()) {
                if (box.buttonRole(button) == QMessageBox::AcceptRole) {
                  button->click();
                  return;
                }
              }
            }, 30000);
          }
          print->click();
          CHECK(messages == 1);
          CHECK(picked == static_cast<int>(index) + 1);
          CHECK(reloads == (expected.answer == Answer::ByHand ? 1 : 0));
          // By hand sent a second job, the backs, over the first one's file.
          CHECK(printed() == (expected.answer == Answer::ByHand ? backs : expected.expected));
          CHECK(QFile::exists(output) == !expected.expected.empty());
          CHECK(choice->currentData().toBool() == (expected.answer == Answer::ByHand));
          CHECK(dialog.isVisible());
        }
        // A printer that can do it all prints without a question.
        choice->setCurrentIndex(0);
        QFile::remove(output);
        print->click();
        CHECK(picked == static_cast<int>(cases.size()) + 1);
        CHECK(printed() == every_side);
      },
      start, {{QStringLiteral("pdfBookPrint/paper"), QStringLiteral("A3")}, {QStringLiteral("pdfBookPrint/dpi"), 150}});
}

// The zoomed preview's part of a side is that part of the whole side, for every way a page
// can sit on a sheet: halves of spreads, upside-down panels, cropped pages, page numbers.
void ui_pdf_book_print_area_matches_whole_side() {
  struct Case {
    const char* name;
    QByteArray bytes;
    std::function<void(patchy::ui::PdfBookPrintOptions&)> set;
    int sheet;
    bool back;
    double pixels{0.5};  // how far off a letter may sit
  };
  const std::vector<Case> cases{
      {"booklet", book_sample_pdf_bytes(), [](patchy::ui::PdfBookPrintOptions&) {}, 1, true},
      {"numbers and fill", book_sample_pdf_bytes(),
       [](patchy::ui::PdfBookPrintOptions& options) {
         options.page_numbers = patchy::ui::BookPageNumbers::All;
         options.fill = true;
       },
       0, false},
      {"zine", book_sample_pdf_bytes(),
       [](patchy::ui::PdfBookPrintOptions& options) { options.style = patchy::BookPrintStyle::MiniZine; }, 0, false},
      {"spreads", spread_pdf_bytes({{7, 0}, {1, 2}, {3, 4}, {5, 6}}),
       [](patchy::ui::PdfBookPrintOptions& options) { options.spreads = patchy::BookSpreads::SplitCoverSpread; }, 0,
       true, 1.0},  // the whole side draws its halves up to a pixel short (Qt's clip)
  };
  constexpr double kDpi = 144.0;
  for (const Case& test : cases) {
    const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_book_area.pdf"), test.bytes);
    QPdfDocument document;
    CHECK(document.load(path) == QPdfDocument::Error::None);
    patchy::ui::PdfBookPrintOptions options;
    options.paper = QPageSize::Letter;
    test.set(options);
    const auto pages = patchy::ui::book_source_pages(options, patchy::ui::book_pdf_page_sizes(document));
    const auto imposition = patchy::ui::book_imposition_for(options, pages);
    const QImage whole = patchy::ui::render_book_sheet_side(document, options, imposition, pages, test.sheet, test.back,
                                                            kDpi);
    CHECK(whole.size() == QSize(1584, 1224));
    for (const QRect& area : {QRect(0, 0, 500, 400), QRect(601, 333, 421, 389), QRect(1100, 830, 484, 394)}) {
      const QImage part = patchy::ui::render_book_sheet_area(document, options, imposition, pages, test.sheet, test.back,
                                                             kDpi, area);
      const double difference = mean_difference(part, whole.copy(area));
      const double drift = one_pixel_drift(whole, area);
      std::printf("[INFO] %s, %d,%d: mean difference %.4f, %.4f for a pixel's drift\n", test.name, area.x(), area.y(),
                  difference, drift);
      CHECK(difference < test.pixels * drift + 0.05);
    }
  }
}

// Waits until the search has nothing left to do and the pages are rendered.
void settle_find(PdfViewerWindow& viewer) {
  CHECK(process_events_until(
      [&viewer] { return !viewer.text_search()->busy() && !viewer.page_view()->render_pending(); }, 15000));
}

std::vector<PdfTextMatch> matches_in(const QString& text, const QString& query, bool match_case = false,
                                     bool whole_words = false) {
  return patchy::ui::find_pdf_text_matches(text, query, {match_case, whole_words});
}

struct FindBar {
  QLineEdit* edit{nullptr};
  QLabel* status{nullptr};
  QLabel* note{nullptr};
  QCheckBox* match_case{nullptr};
  QCheckBox* whole_words{nullptr};
  QWidget* bar{nullptr};
  [[nodiscard]] bool complete() const {
    return edit != nullptr && status != nullptr && note != nullptr && match_case != nullptr &&
           whole_words != nullptr && bar != nullptr;
  }
};

FindBar find_bar_of(PdfViewerWindow& viewer) {
  FindBar bar;
  bar.edit = viewer.findChild<QLineEdit*>(QStringLiteral("pdfViewerFindEdit"));
  bar.status = viewer.findChild<QLabel*>(QStringLiteral("pdfViewerFindStatusLabel"));
  bar.note = viewer.findChild<QLabel*>(QStringLiteral("pdfViewerFindNoteLabel"));
  bar.match_case = viewer.findChild<QCheckBox*>(QStringLiteral("pdfViewerFindMatchCaseCheck"));
  bar.whole_words = viewer.findChild<QCheckBox*>(QStringLiteral("pdfViewerFindWholeWordsCheck"));
  bar.bar = viewer.findChild<QWidget*>(QStringLiteral("pdfViewerFindBar"));
  CHECK(bar.complete());
  return bar;
}

// The settings a find test may change, put back when it ends.
struct FindSettingsGuard {
  SettingsValueRestorer pages{QStringLiteral("pdfViewer/pages")};
  SettingsValueRestorer continuous{QStringLiteral("pdfViewer/continuous")};
  SettingsValueRestorer direction{QStringLiteral("pdfViewer/direction")};
  SettingsValueRestorer zoom{QStringLiteral("pdfViewer/zoom")};
  SettingsValueRestorer sidebar{QStringLiteral("pdfViewer/sidebar")};
  SettingsValueRestorer geometry{QStringLiteral("pdfViewer/geometry")};
  SettingsValueRestorer positions{QStringLiteral("pdfViewer/positions")};
  SettingsValueRestorer match_case{QStringLiteral("pdfViewer/findMatchCase")};
  SettingsValueRestorer whole_words{QStringLiteral("pdfViewer/findWholeWords")};
  FindSettingsGuard() {
    auto settings = patchy::ui::app_settings();
    for (const char* key : {"pdfViewer/pages", "pdfViewer/continuous", "pdfViewer/direction", "pdfViewer/zoom",
                            "pdfViewer/sidebar", "pdfViewer/geometry", "pdfViewer/positions",
                            "pdfViewer/findMatchCase", "pdfViewer/findWholeWords"}) {
      settings.remove(QLatin1String(key));
    }
  }
};

PdfViewerWindow* open_find_viewer(patchy::ui::MainWindow& window, const QString& path, QSize size = QSize(900, 700)) {
  auto* viewer = PdfViewerWindow::open(&window, path, {});
  CHECK(viewer != nullptr);
  if (viewer != nullptr) {
    viewer->resize(size);
    viewer->show();
    QApplication::processEvents();
  }
  return viewer;
}

void close_find_viewer(PdfViewerWindow* viewer) {
  const QPointer<PdfViewerWindow> guard(viewer);
  viewer->close();
  CHECK(process_events_until([&guard] { return guard.isNull(); }));
}

// The matcher alone: case, whole words, line breaks, hyphens at line ends, other scripts.
void ui_pdf_viewer_find_text_matching_rules() {
  using Matches = std::vector<PdfTextMatch>;
  // Case: folded unless asked, in every script.
  CHECK(matches_in(QStringLiteral("Hello World"), QStringLiteral("world")) == Matches({{6, 5}}));
  CHECK(matches_in(QStringLiteral("Hello World"), QStringLiteral("world"), true).empty());
  CHECK(matches_in(QStringLiteral("Hello World"), QStringLiteral("World"), true) == Matches({{6, 5}}));
  // Greek capitals against small letters; the accented word is another word.
  CHECK(matches_in(QStringLiteral("ΣΟΦΙΑ σοφία"),
                   QStringLiteral("σοφια")) == Matches({{0, 5}}));
  // Cyrillic.
  CHECK(matches_in(QStringLiteral("Привет ПРИВЕТ"),
                   QStringLiteral("привет"))
            .size() == 2);
  CHECK(matches_in(QStringLiteral("Привет ПРИВЕТ"),
                   QStringLiteral("привет"), true)
            .empty());
  // Spaces and line breaks: any run is one space, in the text and in the query.
  CHECK(matches_in(QStringLiteral("quick\r\nbrown   fox"), QStringLiteral("quick brown fox")) == Matches({{0, 18}}));
  CHECK(matches_in(QStringLiteral("quick brown fox"), QStringLiteral("quick   brown\tfox")) == Matches({{0, 15}}));
  CHECK(matches_in(QStringLiteral("quick brown fox"), QStringLiteral("   ")).empty());
  CHECK(matches_in(QStringLiteral("quick brown fox"), QString()).empty());
  // A word hyphenated at a line end: the typed hyphen, a soft hyphen, PDFium's two marks.
  CHECK(matches_in(QStringLiteral("an exam-\r\nple here"), QStringLiteral("example")) == Matches({{3, 10}}));
  CHECK(matches_in(QStringLiteral("an exam­\nple here"), QStringLiteral("example")) == Matches({{3, 9}}));
  CHECK(matches_in(QStringLiteral("an exam\x02\r\nple here"), QStringLiteral("example")) == Matches({{3, 10}}));
  CHECK(matches_in(QStringLiteral("an exam\x02ple here"), QStringLiteral("example")) == Matches({{3, 8}}));
  CHECK(matches_in(QStringLiteral("an exam\ufffeple here"), QStringLiteral("example")) == Matches({{3, 8}}));
  CHECK(matches_in(QStringLiteral("an exam￾\r\nple here"), QStringLiteral("example")) == Matches({{3, 10}}));
  // The halves alone still match, and a hyphen inside a line is a hyphen.
  CHECK(matches_in(QStringLiteral("an exam-\r\nple here"), QStringLiteral("exam")) == Matches({{3, 4}}));
  CHECK(matches_in(QStringLiteral("an exam-\r\nple here"), QStringLiteral("ple")) == Matches({{10, 3}}));
  CHECK(matches_in(QStringLiteral("a well-known fact"), QStringLiteral("wellknown")).empty());
  // A compound broken at its own hyphen is found with the hyphen typed, and without.
  CHECK(matches_in(QStringLiteral("a well-\r\nknown fact"), QStringLiteral("well-known")) == Matches({{2, 12}}));
  CHECK(matches_in(QStringLiteral("a well-\r\nknown fact"), QStringLiteral("wellknown")) == Matches({{2, 12}}));
  CHECK(matches_in(QStringLiteral("pages 3-\n5 and on"), QStringLiteral("3-5")) == Matches({{6, 4}}));
  // A dash that ends a line after a space is punctuation, not a broken word.
  CHECK(matches_in(QStringLiteral("stop -\ngo"), QStringLiteral("stopgo")).empty());
  // Ligatures, full-width letters, curly quotes, dashes, soft hyphens inside a line.
  CHECK(matches_in(QStringLiteral("ﬁnd the ofﬁce"), QStringLiteral("office")) == Matches({{8, 5}}));
  CHECK(matches_in(QStringLiteral("ﬁnd the ofﬁce"), QStringLiteral("find")) == Matches({{0, 3}}));
  CHECK(matches_in(QStringLiteral("ＡＢＣ"), QStringLiteral("abc")) == Matches({{0, 3}}));
  CHECK(matches_in(QStringLiteral("it’s “quoted”"), QStringLiteral("it's \"quoted\"")) ==
        Matches({{0, 13}}));
  CHECK(matches_in(QStringLiteral("2019–2020"), QStringLiteral("2019-2020")) == Matches({{0, 9}}));
  CHECK(matches_in(QStringLiteral("co­operate"), QStringLiteral("cooperate")) == Matches({{0, 10}}));
  // Accents count, composed or not, and a match never stops before a letter's accent.
  CHECK(matches_in(QStringLiteral("café café cafe"), QStringLiteral("café")) ==
        Matches({{0, 4}, {5, 5}}));
  CHECK(matches_in(QStringLiteral("café café cafe"), QStringLiteral("cafe")) == Matches({{11, 4}}));
  // Whole words.
  CHECK(matches_in(QStringLiteral("cat concatenate cat."), QStringLiteral("cat")).size() == 3);
  CHECK(matches_in(QStringLiteral("cat concatenate cat."), QStringLiteral("cat"), false, true) ==
        Matches({{0, 3}, {16, 3}}));
  CHECK(matches_in(QStringLiteral("cafés café"), QStringLiteral("café"), false, true) ==
        Matches({{6, 4}}));
  CHECK(matches_in(QStringLiteral("a_cat cat_b (cat)"), QStringLiteral("cat"), false, true) == Matches({{13, 3}}));
  // An end of the query that is not a letter needs no word edge there.
  CHECK(matches_in(QStringLiteral("end. Then"), QStringLiteral("end."), false, true) == Matches({{0, 4}}));
  // Matches never overlap.
  CHECK(matches_in(QStringLiteral("aaaa"), QStringLiteral("aa")) == Matches({{0, 2}, {2, 2}}));
}

// The counts a document gives: every page searched, the options, phrases across lines, and
// the options remembered.
void ui_pdf_viewer_find_text_counts_and_options() {
  FindSettingsGuard settings_guard;
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find.pdf"), find_fixture_pdf_bytes());
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = open_find_viewer(window, path);
  if (viewer == nullptr) {
    return;
  }
  auto* view = viewer->page_view();
  auto* search = viewer->text_search();
  const FindBar bar = find_bar_of(*viewer);
  if (!bar.complete()) {
    return;
  }
  CHECK(!viewer->find_bar_open() && !bar.bar->isVisible());
  // The toolbar button opens the bar.
  auto* find_action = viewer->findChild<QAction*>(QStringLiteral("pdfViewerFindAction"));
  CHECK(find_action != nullptr);
  if (find_action != nullptr) {
    find_action->trigger();
  }
  CHECK(viewer->find_bar_open() && bar.bar->isVisible());
  CHECK(bar.status->text().isEmpty());
  const auto count_of = [&](const QString& query) {
    bar.edit->setText(query);
    settle_find(*viewer);
    return search->match_count();
  };
  CHECK(!bar.match_case->isChecked() && !bar.whole_words->isChecked());
  CHECK(count_of(QStringLiteral("fox")) == 7);
  CHECK(bar.status->text() == QStringLiteral("1 of 7"));
  CHECK(count_of(QStringLiteral("FOX")) == 7);
  bar.match_case->setChecked(true);
  settle_find(*viewer);
  CHECK(search->match_count() == 1);
  CHECK(count_of(QStringLiteral("fox")) == 5);
  bar.whole_words->setChecked(true);
  settle_find(*viewer);
  CHECK(search->match_count() == 4);
  bar.match_case->setChecked(false);
  settle_find(*viewer);
  CHECK(search->match_count() == 6);
  bar.whole_words->setChecked(false);
  settle_find(*viewer);
  CHECK(search->match_count() == 7);
  // Letters past ASCII fold too.
  CHECK(count_of(QStringLiteral("ärger")) == 2);
  bar.match_case->setChecked(true);
  settle_find(*viewer);
  CHECK(search->match_count() == 1);
  bar.match_case->setChecked(false);
  // A phrase across a line break, and across two.
  CHECK(count_of(QStringLiteral("jumps over the lazy")) == 1);
  CHECK(count_of(QStringLiteral("Patchy opens PDF")) == 1);
  CHECK(count_of(QStringLiteral("phrase split across lines")) == 1);
  // Words broken at a line end, whatever PDFium made of the hyphen and the break (Qt 6.8's
  // hands "exam", U+FFFE, "ple" back, with no line break).
  CHECK(search->page_text_for_testing(2).contains(QStringLiteral("exam")));
  CHECK(count_of(QStringLiteral("example")) == 1);
  CHECK(search->current_match().page == 2);
  CHECK(count_of(QStringLiteral("well-known")) == 1);
  CHECK(count_of(QStringLiteral("hyphenated word and a well")) == 1);
  // Nothing found says so, and the step buttons go quiet.
  CHECK(count_of(QStringLiteral("zebra")) == 0);
  CHECK(bar.status->text() == QStringLiteral("No matches"));
  auto* next_button = viewer->findChild<QWidget*>(QStringLiteral("pdfViewerFindNextButton"));
  auto* previous_button = viewer->findChild<QWidget*>(QStringLiteral("pdfViewerFindPreviousButton"));
  CHECK(next_button != nullptr && !next_button->isEnabled());
  CHECK(previous_button != nullptr && !previous_button->isEnabled());
  CHECK(count_of(QStringLiteral("fox")) == 7);
  CHECK(next_button != nullptr && next_button->isEnabled());
  // Clearing the field clears the search.
  CHECK(count_of(QString()) == 0);
  CHECK(!search->active() && bar.status->text().isEmpty());
  Q_UNUSED(view);

  // The options are remembered.
  bar.whole_words->setChecked(true);
  close_find_viewer(viewer);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("pdfViewer/findWholeWords")).toBool());
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("pdfViewer/findMatchCase")).toBool());
  viewer = open_find_viewer(window, path);
  if (viewer == nullptr) {
    return;
  }
  const FindBar again = find_bar_of(*viewer);
  if (again.complete()) {
    CHECK(again.whole_words->isChecked() && !again.match_case->isChecked());
    viewer->open_find_bar();
    again.edit->setText(QStringLiteral("fox"));
    settle_find(*viewer);
    CHECK(viewer->text_search()->match_count() == 6);
  }
  close_find_viewer(viewer);
}

// Next and Previous: the order across pages, around both ends, every key, and the page each
// match turns to in the spread layouts.
void ui_pdf_viewer_find_text_steps_through_matches() {
  FindSettingsGuard settings_guard;
  const QString path =
      write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find_steps.pdf"), find_fixture_pdf_bytes());
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = open_find_viewer(window, path);
  if (viewer == nullptr) {
    return;
  }
  auto* view = viewer->page_view();
  auto* search = viewer->text_search();
  const FindBar bar = find_bar_of(*viewer);
  if (!bar.complete()) {
    return;
  }
  view->set_continuous(false);
  view->set_fit_mode(patchy::PageFitMode::WholePage);
  view->set_spread_mode(patchy::PageSpreadMode::Single);
  view->first_page();
  view->setFocus();
  // Ctrl+F opens the bar with the keyboard in the field.
  QTest::keyClick(view, Qt::Key_F, Qt::ControlModifier);
  CHECK(viewer->find_bar_open() && bar.bar->isVisible());
  if (viewer->isActiveWindow()) {
    CHECK(QApplication::focusWidget() == bar.edit);
  }
  QTest::keyClicks(bar.edit, QStringLiteral("fox"));
  settle_find(*viewer);
  const auto expect = [&](const char* what, int number, int page) {
    settle_find(*viewer);
    const QString wanted = QStringLiteral("%1 of 7").arg(number);
    if (bar.status->text() != wanted || search->current_match().page != page || view->current_page() != page) {
      std::cout << "  " << what << ": status \"" << bar.status->text().toStdString() << "\" (wanted \""
                << wanted.toStdString() << "\"), match on page " << search->current_match().page + 1
                << ", page shown " << view->current_page() + 1 << " (wanted " << page + 1 << ")\n";
      CHECK(false);
    }
  };
  expect("typed", 1, 0);
  CHECK(bar.note->text().isEmpty());
  // Enter walks forward through page 2's five matches, then to page 5.
  for (int number = 2; number <= 6; ++number) {
    QTest::keyClick(bar.edit, Qt::Key_Return);
    expect("Enter", number, 1);
  }
  QTest::keyClick(bar.edit, Qt::Key_Return);
  expect("Enter to the last", 7, 4);
  CHECK(bar.note->text().isEmpty());
  // Past the last match: around to the first, with a note.
  QTest::keyClick(bar.edit, Qt::Key_Return);
  expect("Enter around the end", 1, 0);
  CHECK(bar.note->text() == QStringLiteral("Reached the end, continued from the start"));
  // Shift+Enter goes back, around the start.
  QTest::keyClick(bar.edit, Qt::Key_Return, Qt::ShiftModifier);
  expect("Shift+Enter around the start", 7, 4);
  CHECK(bar.note->text() == QStringLiteral("Reached the start, continued from the end"));
  QTest::keyClick(bar.edit, Qt::Key_Return, Qt::ShiftModifier);
  expect("Shift+Enter", 6, 1);
  // The keypad's Enter is Enter.
  QTest::keyClick(bar.edit, Qt::Key_Enter, Qt::KeypadModifier);
  expect("keypad Enter", 7, 4);
  // F3 and Ctrl+G, with Shift for back, from the field and from the pages.
  QTest::keyClick(bar.edit, Qt::Key_F3);
  expect("F3 in the field", 1, 0);
  view->setFocus();
  QTest::keyClick(view, Qt::Key_F3);
  expect("F3", 2, 1);
  QTest::keyClick(view, Qt::Key_F3, Qt::ShiftModifier);
  expect("Shift+F3", 1, 0);
  QTest::keyClick(view, Qt::Key_G, Qt::ControlModifier);
  expect("Ctrl+G", 2, 1);
  QTest::keyClick(view, Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier);
  expect("Ctrl+Shift+G", 1, 0);
  // The buttons.
  auto* next_button = viewer->findChild<QAbstractButton*>(QStringLiteral("pdfViewerFindNextButton"));
  auto* previous_button = viewer->findChild<QAbstractButton*>(QStringLiteral("pdfViewerFindPreviousButton"));
  CHECK(next_button != nullptr && previous_button != nullptr);
  if (next_button != nullptr && previous_button != nullptr) {
    next_button->click();
    expect("Next button", 2, 1);
    previous_button->click();
    expect("Previous button", 1, 0);
  }

  // Esc closes the bar, clears the search and hands the keyboard back to the pages.
  bar.edit->setFocus();
  QTest::keyClick(bar.edit, Qt::Key_Escape);
  CHECK(!viewer->find_bar_open() && !bar.bar->isVisible() && !search->active());
  if (viewer->isActiveWindow()) {
    CHECK(QApplication::focusWidget() == view);
  }
  // Opened again on another page, the same text is searched from that page on.
  view->go_to_page(4);
  QTest::keyClick(view, Qt::Key_F, Qt::ControlModifier);
  CHECK(viewer->find_bar_open() && bar.edit->text() == QStringLiteral("fox"));
  CHECK(bar.edit->selectedText() == QStringLiteral("fox"));
  expect("reopened on page 5", 7, 4);
  // Esc on the pages closes it too; F3 with the bar closed opens it and finds from here.
  view->setFocus();
  QTest::keyClick(view, Qt::Key_Escape);
  CHECK(!viewer->find_bar_open());
  view->go_to_page(1);
  QTest::keyClick(view, Qt::Key_F3);
  CHECK(viewer->find_bar_open());
  expect("F3 with the bar closed", 2, 1);
  // Typing on keeps the place while the match still fits.
  QTest::keyClick(bar.edit, Qt::Key_Return);
  expect("Enter", 3, 1);
  bar.edit->setText(QStringLiteral("fo"));
  settle_find(*viewer);
  CHECK(search->match_count() == 7 && search->current_index() == 2);
  bar.edit->setText(QStringLiteral("fox"));
  expect("typed on", 3, 1);

  // Two pages side by side: the row that holds the match is the one shown.
  const auto step_to_page = [&](int page, bool forward) {
    for (int tries = 0; tries < 8 && search->current_match().page != page; ++tries) {
      forward ? viewer->find_next() : viewer->find_previous();
    }
    settle_find(*viewer);
    CHECK(search->current_match().page == page);
  };
  const auto on_the_right = [&] {
    const QRectF rect = view->current_text_match_rect_for_testing();
    CHECK(!rect.isEmpty());
    return rect.center().x() > view->viewport()->width() / 2.0;
  };
  view->set_spread_mode(patchy::PageSpreadMode::TwoPages);
  step_to_page(4, true);
  CHECK(view->current_pages() == std::vector<int>({4}));
  step_to_page(1, false);
  CHECK(view->current_pages() == std::vector<int>({0, 1}));
  CHECK(on_the_right());
  step_to_page(0, false);
  CHECK(view->current_pages() == std::vector<int>({0, 1}));
  CHECK(!on_the_right());
  // The cover alone: page 2 is the left page of the second row.
  view->set_spread_mode(patchy::PageSpreadMode::TwoPagesCoverAlone);
  step_to_page(1, true);
  CHECK(view->current_pages() == std::vector<int>({1, 2}));
  CHECK(!on_the_right());
  step_to_page(4, true);
  CHECK(view->current_pages() == std::vector<int>({3, 4}));
  CHECK(on_the_right());
  // Right to left puts the earlier page of each row on the right.
  view->set_reading_direction(patchy::PageReadingDirection::RightToLeft);
  step_to_page(1, true);
  CHECK(view->current_pages() == std::vector<int>({1, 2}));
  CHECK(on_the_right());
  step_to_page(4, true);
  CHECK(view->current_pages() == std::vector<int>({3, 4}));
  CHECK(!on_the_right());
  step_to_page(0, true);
  CHECK(view->current_pages() == std::vector<int>({0}));
  close_find_viewer(viewer);
}

// Highlights sit on the text they mark through scrolling, zoom, rotation and detail renders,
// the current one in its own color and in view.
void ui_pdf_viewer_find_text_highlights_follow_the_page() {
  FindSettingsGuard settings_guard;
  const QString path =
      write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find_marks.pdf"), find_fixture_pdf_bytes());
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = open_find_viewer(window, path);
  if (viewer == nullptr) {
    return;
  }
  auto* view = viewer->page_view();
  auto* search = viewer->text_search();
  const FindBar bar = find_bar_of(*viewer);
  if (!bar.complete()) {
    return;
  }
  view->set_continuous(true);
  view->set_spread_mode(patchy::PageSpreadMode::Single);
  view->set_zoom_percent(150.0);
  view->first_page();
  viewer->open_find_bar();

  // What the window shows inside the current match: paper tinted with the current-match
  // color, and the letters under it.
  struct Marked {
    QRectF rect;
    int tinted{0};
    int ink{0};
    bool in_view{false};
  };
  const auto current_mark = [&] {
    settle_find(*viewer);
    Marked marked;
    marked.rect = view->current_text_match_rect_for_testing();
    const QRect inside = marked.rect.toAlignedRect();
    marked.in_view = !marked.rect.isEmpty() && view->viewport()->rect().contains(inside);
    if (!marked.in_view) {
      return marked;
    }
    const QImage image = view->viewport()->grab().toImage();
    const double ratio = image.devicePixelRatio();
    for (int y = inside.top(); y <= inside.bottom(); ++y) {
      for (int x = inside.left(); x <= inside.right(); ++x) {
        const QColor color = image.pixelColor(static_cast<int>(x * ratio), static_cast<int>(y * ratio));
        // #ff7a00 at 55% over white paper is about (255, 182, 115).
        if (color.red() > 240 && std::abs(color.green() - 182) < 18 && std::abs(color.blue() - 115) < 18) {
          ++marked.tinted;
        } else if (color.red() < 190 && color.blue() < 90) {
          ++marked.ink;
        }
      }
    }
    return marked;
  };
  const auto report = [](const char* what, const Marked& marked) {
    std::cout << "  " << what << ": match at " << marked.rect.x() << "," << marked.rect.y() << " "
              << marked.rect.width() << "x" << marked.rect.height() << ", in view " << marked.in_view
              << ", tinted " << marked.tinted << ", ink " << marked.ink << "\n";
  };
  const auto good = [](const Marked& marked) { return marked.in_view && marked.tinted > 40 && marked.ink > 20; };

  // A match four pages down scrolls into view.
  bar.edit->setText(QStringLiteral("last fox"));
  const Marked far = current_mark();
  CHECK(search->match_count() == 1 && search->current_match().page == 4);
  if (!good(far)) {
    report("scrolled to", far);
    CHECK(false);
  }
  CHECK(view->current_page() == 4);
  // "last fox" is the second line of its page, 30 pt from the left: the mark starts there
  // (The and a space come first) and is one line high.
  CHECK(far.rect.height() > 14.0 && far.rect.height() < 60.0);
  CHECK(far.rect.width() > 60.0 && far.rect.width() < 200.0);

  // Zoomed, the mark grows with the page and stays on its letters.
  view->set_zoom_percent(300.0);
  view->show_current_text_match();
  const Marked zoomed = current_mark();
  if (!good(zoomed) || std::abs(zoomed.rect.width() / far.rect.width() - 2.0) > 0.2) {
    report("at 150%", far);
    report("at 300%", zoomed);
    CHECK(false);
  }
  // Past a whole-page image the page is drawn from a detail render; the mark still fits.
  view->set_zoom_percent(800.0);
  view->show_current_text_match();
  const Marked detailed = current_mark();
  CHECK(view->cached_width_for_testing(4) >= 3000);
  if (!good(detailed)) {
    report("at 800%", detailed);
    CHECK(false);
  }
  // Every quarter turn: the mark turns with the page.
  view->set_zoom_percent(150.0);
  for (int turn = 1; turn <= 4; ++turn) {
    view->rotate_clockwise();
    view->show_current_text_match();
    const Marked turned = current_mark();
    const bool upright = turn % 2 == 0;
    if (!good(turned) || (turned.rect.width() > turned.rect.height()) != upright) {
      report("turned", turned);
      CHECK(false);
    }
  }

  // The other matches of a page are marked in the plain color: page 2 has five "fox", one
  // of them current.
  bar.edit->clear();
  view->go_to_page(1);
  bar.edit->setText(QStringLiteral("fox"));
  settle_find(*viewer);
  CHECK(search->match_count() == 7 && search->current_match().page == 1);
  const auto* found = search->page_matches(1);
  CHECK(found != nullptr && found->matches.size() == 5);
  if (found != nullptr) {
    for (const auto& rects : found->rects) {
      CHECK(!rects.isEmpty());
    }
  }
  {
    const QImage image = view->viewport()->grab().toImage();
    int plain = 0;
    int strong = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const QColor color = image.pixelColor(x, y);
        // #ffd400 at 42% over white paper is about (255, 237, 148).
        if (color.red() > 240 && std::abs(color.green() - 237) < 12 && std::abs(color.blue() - 148) < 18) {
          ++plain;
        } else if (color.red() > 240 && std::abs(color.green() - 182) < 18 && std::abs(color.blue() - 115) < 18) {
          ++strong;
        }
      }
    }
    if (plain < 4 * 40 || strong < 40 || plain < 2 * strong) {
      std::cout << "  page 2: plain " << plain << ", current " << strong << "\n";
      CHECK(false);
    }
  }
  // Closing the bar takes the marks away.
  viewer->close_find_bar();
  settle_find(*viewer);
  {
    const QImage image = view->viewport()->grab().toImage();
    int marked = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const QColor color = image.pixelColor(x, y);
        if (color.red() > 240 && color.blue() < 170 && color.green() > 150) {
          ++marked;
        }
      }
    }
    CHECK(marked == 0);
  }
  close_find_viewer(viewer);
}

// The find keys as the window system delivers them: to the viewer's window, through Qt's
// shortcut map and every application event filter, to whatever holds the keyboard.
// QTest::keyClick on a widget hands the key to that widget whatever has the focus, so the
// tests above cannot see a key that goes to the wrong place.
void ui_pdf_viewer_find_text_keys_work_as_typed() {
  FindSettingsGuard settings_guard;
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  const QString path =
      write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find_keys.pdf"), find_fixture_pdf_bytes());
  patchy::ui::MainWindow window;
  show_window(window);
  // The main window in use first, so its hotkeys and event filters are live: a document
  // open and a tool key typed.
  MainWindowTestAccess::create_document(window, 64, 64);
  CHECK(process_events_until([&window] { return window.isActiveWindow(); }));
  QTest::keyClick(window.windowHandle(), Qt::Key_B);
  const auto sessions = MainWindowTestAccess::session_count(window);
  MainWindowTestAccess::open_document_path_as_user(window, path);
  auto* viewer = window.findChild<PdfViewerWindow*>();
  CHECK(viewer != nullptr);
  if (viewer == nullptr) {
    return;
  }
  CHECK(process_events_until([viewer] { return viewer->isActiveWindow(); }));
  auto* view = viewer->page_view();
  auto* search = viewer->text_search();
  const FindBar bar = find_bar_of(*viewer);
  QWindow* handle = viewer->windowHandle();
  CHECK(handle != nullptr);
  if (!bar.complete() || handle == nullptr) {
    return;
  }
  view->set_continuous(false);
  view->set_fit_mode(patchy::PageFitMode::WholePage);
  view->set_spread_mode(patchy::PageSpreadMode::Single);
  view->first_page();
  view->setFocus();
  const auto type = [handle](Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QTest::keyClick(handle, key, modifiers);
  };
  const auto type_text = [handle](const char* text) {
    for (const char* letter = text; *letter != '\0'; ++letter) {
      QTest::keyClick(handle, *letter);
    }
  };
  // Says what went wrong and goes on, so one run lists every key that fails.
  const auto expect = [&](const char* what, int number, int page) {
    settle_find(*viewer);
    const QString wanted = QStringLiteral("%1 of 7").arg(number);
    if (bar.status->text() != wanted || search->current_match().page != page || view->current_page() != page) {
      std::cout << "  " << what << ": status \"" << bar.status->text().toStdString() << "\" (wanted \""
                << wanted.toStdString() << "\"), match on page " << search->current_match().page + 1
                << ", page shown " << view->current_page() + 1 << " (wanted " << page + 1 << ")\n";
      CHECK(false);
    }
  };
  // Every key that steps, forward then back, from where the keyboard is now.
  const auto step_keys = [&](const std::string& where, bool with_enter) {
    const auto there_and_back = [&](const char* name, Qt::Key key, Qt::KeyboardModifiers forward,
                                    Qt::KeyboardModifiers back) {
      type(key, forward);
      expect((std::string(name) + " " + where).c_str(), 2, 1);
      type(key, back);
      expect((std::string("back with ") + name + " " + where).c_str(), 1, 0);
    };
    if (with_enter) {
      there_and_back("Enter", Qt::Key_Return, Qt::NoModifier, Qt::ShiftModifier);
      there_and_back("keypad Enter", Qt::Key_Enter, Qt::KeypadModifier, Qt::KeypadModifier | Qt::ShiftModifier);
    }
    there_and_back("F3", Qt::Key_F3, Qt::NoModifier, Qt::ShiftModifier);
    there_and_back("Ctrl+G", Qt::Key_G, Qt::ControlModifier, Qt::ControlModifier | Qt::ShiftModifier);
  };

  // The step buttons' tips name the keys that work, as this platform writes them.
  for (const auto& [name, standard] : {std::pair{"pdfViewerFindNextButton", QKeySequence::FindNext},
                                       std::pair{"pdfViewerFindPreviousButton", QKeySequence::FindPrevious}}) {
    auto* button = viewer->findChild<QWidget*>(QLatin1String(name));
    CHECK(button != nullptr);
    if (button != nullptr) {
      const QString tip = button->toolTip();
      CHECK(tip.contains(QKeySequence(standard).toString(QKeySequence::NativeText)));
      CHECK(tip.contains(QStringLiteral(", ")) && !tip.contains(QLatin1Char('%')));
#if !defined(Q_OS_MACOS)
      CHECK(tip.contains(QStringLiteral("Enter")));
#endif
    }
  }
  // Ctrl+F on the pages opens the bar; the letters typed next land in its field.
  type(Qt::Key_F, Qt::ControlModifier);
  CHECK(viewer->find_bar_open());
  CHECK(viewer->focusWidget() == bar.edit);
  type_text("fox");
  CHECK(bar.edit->text() == QStringLiteral("fox"));
  expect("typed", 1, 0);
  step_keys("in the field", true);
  // On the pages (a click on a page puts the keyboard there).
  view->setFocus(Qt::MouseFocusReason);
  CHECK(viewer->focusWidget() == view);
  step_keys("on the pages", true);
  // On an option's check box (a click on it leaves the keyboard there). Space is still its.
  bar.whole_words->setFocus(Qt::MouseFocusReason);
  step_keys("on Whole words", true);
  type(Qt::Key_Space);
  CHECK(bar.whole_words->isChecked());
  type(Qt::Key_Space);
  CHECK(!bar.whole_words->isChecked());
  expect("after Space on Whole words", 1, 0);
  // On the sidebar's page list and its buttons.
  if (auto* thumbnails = viewer->findChild<QListWidget*>(QStringLiteral("pdfViewerThumbnails")); thumbnails != nullptr) {
    thumbnails->setFocus(Qt::MouseFocusReason);
    step_keys("on the page list", true);
  }
  // In the page field Enter belongs to the field: it goes to the page typed, and the
  // match stays. F3 still steps from there.
  auto* page_spin = viewer->findChild<QSpinBox*>(QStringLiteral("pdfViewerPageSpin"));
  CHECK(page_spin != nullptr);
  if (page_spin != nullptr) {
    page_spin->setFocus(Qt::MouseFocusReason);
    page_spin->selectAll();
    type(Qt::Key_5);
    type(Qt::Key_Return);
    settle_find(*viewer);
    CHECK(view->current_page() == 4);
    CHECK(search->current_index() == 0 && bar.status->text() == QStringLiteral("1 of 7"));
    page_spin->setFocus(Qt::MouseFocusReason);
    step_keys("in the page field", false);
  }

  // Enter typed right behind the text, before the search has answered (the text is set
  // here in one go, so no answer can come in between), is not lost: it steps on from the
  // first match once that is known, as it would have a moment later.
  const auto search_afresh = [&] {
    bar.edit->setFocus(Qt::MouseFocusReason);
    bar.edit->clear();
    settle_find(*viewer);
    view->first_page();
    bar.edit->setText(QStringLiteral("fox"));
    CHECK(search->searching() && !search->current_match().valid());
  };
  search_afresh();
  type(Qt::Key_Return);
  expect("Enter right behind the text", 2, 1);
  type(Qt::Key_Return);
  expect("the next Enter", 3, 1);
  search_afresh();
  type(Qt::Key_Return, Qt::ShiftModifier);
  expect("Shift+Enter right behind the text", 7, 4);
  CHECK(bar.note->text() == QStringLiteral("Reached the start, continued from the end"));
  search_afresh();
  type(Qt::Key_F3);
  type(Qt::Key_F3);
  expect("F3 twice right behind the text", 3, 1);
  // A step waiting for a search that finds nothing goes nowhere.
  bar.edit->clear();
  bar.edit->setText(QStringLiteral("zebra"));
  type(Qt::Key_Return);
  settle_find(*viewer);
  CHECK(bar.status->text() == QStringLiteral("No matches"));
  bar.edit->clear();
  view->first_page();
  bar.edit->setText(QStringLiteral("fox"));
  expect("after a search with no match", 1, 0);
  type(Qt::Key_Return);
  expect("then Enter", 2, 1);

  // Esc on the pages closes the bar; F3 opens it again and finds from the page shown.
  view->setFocus(Qt::MouseFocusReason);
  type(Qt::Key_Escape);
  CHECK(!viewer->find_bar_open() && !search->active());
  type(Qt::Key_F3, Qt::ShiftModifier);
  CHECK(viewer->find_bar_open());
  expect("Shift+F3 with the bar closed", 2, 1);
  // Esc in the field closes it too.
  type(Qt::Key_Escape);
  CHECK(!viewer->find_bar_open());
  // With the bar closed Enter on the pages is nobody's key: nothing opens, nothing moves.
  type(Qt::Key_Return);
  CHECK(!viewer->find_bar_open());
  // Space on the pages turns the page; the main window's hold-Space-to-pan, which reaches
  // into the windows it owns, leaves the viewer's Space alone.
  view->setFocus(Qt::MouseFocusReason);
  view->first_page();
  type(Qt::Key_Space);
  CHECK(view->current_page() == 1);
  type(Qt::Key_Space, Qt::ShiftModifier);
  CHECK(view->current_page() == 0);
  // None of this reached the main window: no document opened, closed or changed tool.
  CHECK(MainWindowTestAccess::session_count(window) == sessions);
  close_find_viewer(viewer);
}

// A scan has pages and no text: the bar says so instead of "No matches".
void ui_pdf_viewer_find_text_reports_no_text_layer() {
  FindSettingsGuard settings_guard;
  const QString path = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find_scan.pdf"), numbered_pdf_bytes(3));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = open_find_viewer(window, path);
  if (viewer == nullptr) {
    return;
  }
  const FindBar bar = find_bar_of(*viewer);
  if (!bar.complete()) {
    return;
  }
  viewer->open_find_bar();
  bar.edit->setText(QStringLiteral("fox"));
  settle_find(*viewer);
  CHECK(viewer->text_search()->match_count() == 0);
  CHECK(viewer->text_search()->text_layer() == patchy::ui::PdfTextSearch::TextLayer::Absent);
  CHECK(bar.status->text() == QStringLiteral("This PDF has no searchable text"));
  // Steps do nothing and say nothing.
  QTest::keyClick(bar.edit, Qt::Key_Return);
  QTest::keyClick(bar.edit, Qt::Key_Return, Qt::ShiftModifier);
  CHECK(bar.note->text().isEmpty());
  close_find_viewer(viewer);

  // A document with text on some pages only is searched like any other.
  const QString mixed = write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find_mixed.pdf"), find_fixture_pdf_bytes());
  viewer = open_find_viewer(window, mixed);
  if (viewer == nullptr) {
    return;
  }
  const FindBar mixed_bar = find_bar_of(*viewer);
  if (mixed_bar.complete()) {
    viewer->open_find_bar();
    mixed_bar.edit->setText(QStringLiteral("zebra"));
    settle_find(*viewer);
    CHECK(viewer->text_search()->text_layer() == patchy::ui::PdfTextSearch::TextLayer::Present);
    CHECK(mixed_bar.status->text() == QStringLiteral("No matches"));
  }
  close_find_viewer(viewer);
}

// The viewer with a search under way on a document of ordinary prose, in both schemes'
// guard: the picture for the feature's card.
void ui_pdf_viewer_find_text_sample_document() {
  FindSettingsGuard settings_guard;
  const QString path =
      write_file(QStringLiteral("test-artifacts/ui_pdf_viewer_find_sample.pdf"), find_sample_pdf_bytes());
  patchy::ui::MainWindow window;
  show_window(window);
  auto* viewer = open_find_viewer(window, path, QSize(1240, 820));
  if (viewer == nullptr) {
    return;
  }
  auto* view = viewer->page_view();
  auto* search = viewer->text_search();
  const FindBar bar = find_bar_of(*viewer);
  if (!bar.complete()) {
    return;
  }
  view->set_continuous(false);
  view->set_spread_mode(patchy::PageSpreadMode::TwoPages);
  view->set_fit_mode(patchy::PageFitMode::WholePage);
  viewer->open_find_bar();
  bar.edit->setText(QStringLiteral("layer"));
  settle_find(*viewer);
  // Counted by hand in find_sample_pdf_bytes: 42 in all; Whole words leaves "layers" and
  // "layered" out (27); Match case leaves the five "Layers" out (37).
  const int all = search->match_count();
  bar.whole_words->setChecked(true);
  settle_find(*viewer);
  const int whole = search->match_count();
  bar.whole_words->setChecked(false);
  bar.match_case->setChecked(true);
  settle_find(*viewer);
  const int cased = search->match_count();
  bar.match_case->setChecked(false);
  if (all != 42 || whole != 27 || cased != 37) {
    std::cout << "  \"layer\": " << all << " in all, " << whole << " as a whole word, " << cased
              << " with its case\n";
    CHECK(false);
  }
  // The two words broken at line ends.
  bar.edit->setText(QStringLiteral("non-destructive editing"));
  settle_find(*viewer);
  CHECK(search->match_count() == 1 && search->current_match().page == 2);
  bar.edit->setText(QStringLiteral("adjustment layer"));
  settle_find(*viewer);
  CHECK(search->match_count() == 4);
  // From the first page again: a cleared field forgets the place.
  bar.edit->clear();
  view->first_page();
  bar.edit->setText(QStringLiteral("layer"));
  settle_find(*viewer);
  CHECK(bar.status->text() == QStringLiteral("1 of %1").arg(all));
  viewer->find_next();
  viewer->find_next();
  settle_find(*viewer);
  CHECK(bar.status->text() == QStringLiteral("3 of %1").arg(all));
  // The thumbnails too, so the picture is whole.
  (void)process_events_until([] { return false; }, 300);
  settle_find(*viewer);
  patchy::test::ui::save_widget_artifact("ui_pdf_viewer_find_text", *viewer);
  close_find_viewer(viewer);
}

// --- Illustrator .ai files (GitHub issue 778) -------------------------------------------
//
// An .ai from Illustrator 9 or later is a PDF file and opens through every PDF route; an
// .ai saved without PDF content and a PostScript .ai say what they are instead.

// One page with a 2 x 2 picture on it, for Import PDF's Images choice.
QByteArray picture_pdf_bytes() {
  const std::string samples({'\xFF', '\x00', '\x00', '\x00', '\xFF', '\x00', '\x00', '\x00', '\xFF', '\xFF', '\xFF',
                             '\xFF'});
  const std::string content = "q 100 0 0 100 50 100 cm /Im0 Do Q";
  return pdf_from_objects(
      {"<</Type/Catalog/Pages 2 0 R>>", "<</Type/Pages/Kids[3 0 R]/Count 1>>",
       "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 300]/Contents 4 0 R/Resources<</XObject<</Im0 5 0 R>>>>>>",
       "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
       "<</Type/XObject/Subtype/Image/Width 2/Height 2/ColorSpace/DeviceRGB/BitsPerComponent 8/Length 12>>\nstream\n" +
           samples + "\nendstream"});
}

// The page Illustrator writes when "Create PDF Compatible File" is off: nothing but a note,
// its lines separate strings. Made up here in the note's shape; no Adobe file is involved.
QByteArray without_pdf_content_bytes() {
  const std::string content =
      "BT /F1 12 Tf 14 TL 40 250 Td (This is an Adobe Illustrator File that was) Tj T* "
      "(saved without PDF Content.) Tj T* (To Place or open this file in other) Tj T* "
      "(applications, it should be re-saved from) Tj ET";
  return pdf_from_objects(
      {"<</Type/Catalog/Pages 2 0 R>>", "<</Type/Pages/Kids[3 0 R]/Count 1>>",
       "<</Type/Page/Parent 2 0 R/MediaBox[0 0 400 300]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>",
       "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
       "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>"});
}

// Runs `source` the way --run-script does: no dialogs, failures to the log.
bool run_unattended_script(patchy::ui::MainWindow& window, const QString& source) {
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("test-script");
  options.unattended = true;
  (void)host.run_source(source, std::move(options));
  patchy::test::ui::scripting_support::wait_for_run_end(host);
  CHECK(!host.run_active());
  return !host.last_run_had_error();
}

// Opens `path` the way File > Open does and returns the text of the Open failed box, empty
// when none came up.
QString open_failed_text(patchy::ui::MainWindow& window, const QString& path) {
  QString text;
  bool answered = false;
  QTimer poll;
  poll.setInterval(10);
  QObject::connect(&poll, &QTimer::timeout, [&] {
    auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("openFailedMessageBox")));
    if (box == nullptr || !box->isVisible()) {
      return;
    }
    poll.stop();
    text = box->text();
    answered = true;
    box->reject();
  });
  poll.start();
  MainWindowTestAccess::open_document_path_as_user(window, path);
  (void)process_events_until([&] { return answered; }, 3000);
  poll.stop();
  return text;
}

void ui_illustrator_ai_opens_like_a_pdf() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), true);
  // A Unicode folder and name: .ai is a new way into the PDF readers.
  const auto dir =
      patchy::ui::to_qstring(std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"illustrator-open")));
  const auto stem = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem));
  const QString art = write_file(QDir(dir).filePath(stem + QStringLiteral(" art.ai")), numbered_pdf_bytes(3));
  const QString pictures = write_file(QDir(dir).filePath(QStringLiteral("pictures.ai")), picture_pdf_bytes());
  const QString scripted = write_file(QDir(dir).filePath(QStringLiteral("scripted.AI")), numbered_pdf_bytes(1));
  QByteArray art_bytes;
  {
    QFile file(art);
    CHECK(file.open(QIODevice::ReadOnly));
    art_bytes = file.readAll();
  }
  CHECK(patchy::ui::MainWindow::openable_file_extensions().contains(QStringLiteral("ai")));

  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(art)});
    QDragEnterEvent enter(drag_event_position(QPoint(50, 50)), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    CHECK(MainWindowTestAccess::accept_open_file_drag(window, &enter));
  }

  // Open goes to the PDF viewer, as for a .pdf: no import dialog, no document.
  MainWindowTestAccess::open_document_path_as_user(window, art);
  auto* viewer = window.findChild<PdfViewerWindow*>();
  CHECK(viewer != nullptr);
  if (viewer == nullptr) {
    return;
  }
  CHECK(viewer->isVisible());
  CHECK(viewer->page_view()->page_count() == 3);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before);

  // The viewer's Edit...: Import PDF with its choices, here editable shapes.
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_dialog](QDialog& dialog) {
    saw_dialog = true;
    auto* pages = dialog.findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* target = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    CHECK(pages != nullptr && mode != nullptr && target != nullptr && resolution != nullptr &&
          import_button != nullptr);
    if (pages == nullptr || mode == nullptr || target == nullptr || resolution == nullptr ||
        import_button == nullptr) {
      dialog.reject();
      return;
    }
    CHECK(pages->count() == 3);
    CHECK(mode->findData(QStringLiteral("editable")) >= 0);
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("pdfImportImagesRadio")) != nullptr);
    pages->clearSelection();
    pages->item(0)->setSelected(true);
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QStringLiteral("72"));
    import_button->click();
  });
  const QPointer<PdfViewerWindow> guard(viewer);
  viewer->edit_pages();
  CHECK(saw_dialog);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 1) {
    return;
  }
  CHECK(process_events_until([&guard] { return guard.isNull(); }));
  CHECK(QFileInfo(MainWindowTestAccess::active_session_path(window)) == QFileInfo(art));
  CHECK(MainWindowTestAccess::document(window).width() == static_cast<int>(kPageWidth));
  bool has_shape = false;
  for (const auto& layer : std::as_const(MainWindowTestAccess::document(window)).layers()) {
    has_shape = has_shape || patchy::layer_is_vector_shape(layer);
  }
  CHECK(has_shape);
  // No note about the name: an .ai that is a PDF is nothing to remark on.
  QApplication::processEvents();
  CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral(".ai")));

  // Save never writes an .ai: it asks for a name, a Patchy type by default.
  {
    QString suggested;
    bool answered = false;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, [&] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
      if (dialog == nullptr || !dialog->isVisible()) {
        return;
      }
      poll.stop();
      const auto selected = dialog->selectedFiles();
      suggested = selected.isEmpty() ? QString() : QFileInfo(selected.first()).fileName();
      answered = true;
      dialog->reject();
    });
    poll.start();
    CHECK(!MainWindowTestAccess::save_document(window));
    poll.stop();
    CHECK(answered);
    CHECK(suggested == stem + QStringLiteral(" art.psd"));
    QFile file(art);
    CHECK(file.open(QIODevice::ReadOnly));
    CHECK(file.readAll() == art_bytes);
  }

  // With the viewer turned off in Preferences, Open shows Import PDF, and its Images
  // choice names the documents after the file without its .ai.
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  bool saw_images = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_images](QDialog& dialog) {
    saw_images = true;
    auto* images_radio = dialog.findChild<QAbstractButton*>(QStringLiteral("pdfImportImagesRadio"));
    auto* images = dialog.findChild<QListWidget*>(QStringLiteral("pdfImportImagesList"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    CHECK(images_radio != nullptr && images != nullptr && import_button != nullptr);
    if (images_radio == nullptr || images == nullptr || import_button == nullptr) {
      dialog.reject();
      return;
    }
    images_radio->click();
    QApplication::processEvents();
    CHECK(images->count() == 1);
    if (images->count() == 1) {
      CHECK(images->item(0)->text().startsWith(QStringLiteral("pictures-1")));
    }
    patchy::test::ui::save_widget_artifact("ui_illustrator_ai_import_dialog", dialog);
    import_button->click();
  });
  MainWindowTestAccess::open_document_path_as_user(window, pictures);
  CHECK(saw_images);
  CHECK(window.findChild<PdfViewerWindow*>() == nullptr);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 2);
  if (MainWindowTestAccess::session_count(window) == sessions_before + 2) {
    CHECK(MainWindowTestAccess::session_title(window, sessions_before + 1) == QStringLiteral("pictures-1"));
    CHECK(MainWindowTestAccess::session_document(window, sessions_before + 1).width() == 2);
  }

  // An unattended script's app.open takes the first page flattened, with no dialog and
  // whatever the letter case of the extension, and app.pdfImages reads the same file.
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfResolution"), 72);
  const auto js_path = [](const QString& path) { return QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')); };
  CHECK(run_unattended_script(
      window, QStringLiteral("var doc = app.open('%1');"
                             "if (doc.width !== 200 || doc.height !== 300) throw new Error('size ' + doc.width);"
                             "if (app.pdfImages('%2').length !== 1) throw new Error('images');"
                             "console.log('illustrator-open-ok');")
                  .arg(js_path(scripted), js_path(pictures))));
  CHECK(patchy::test::ui::scripting_support::backlog_contains(window, QStringLiteral("illustrator-open-ok")));
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 3);
}

void ui_illustrator_ai_without_pdf_content_or_postscript_says_so() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer positions_setting(QStringLiteral("pdfViewer/positions"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  const auto dir =
      patchy::ui::to_qstring(std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"illustrator-unreadable")));
  const QString placeholder = write_file(QDir(dir).filePath(QStringLiteral("no-pdf-content.ai")), without_pdf_content_bytes());
  const QString postscript = write_file(
      QDir(dir).filePath(QStringLiteral("old.ai")),
      QByteArray("%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator(R) 8.0\n%%BoundingBox: 0 0 100 100\n%%EndComments\n"
                 "0 0 moveto 100 100 lineto stroke\n%%EOF\n"));
  // The same page under a .pdf name is an ordinary PDF: the check is about .ai files.
  const QString as_pdf = write_file(QDir(dir).filePath(QStringLiteral("note.pdf")), without_pdf_content_bytes());
  QImage image(8, 6, QImage::Format_RGB32);
  image.fill(QColor(200, 40, 40));
  const QString png_as_ai = QDir(dir).filePath(QStringLiteral("picture.ai"));
  CHECK(image.save(png_as_ai, "PNG"));

  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  bool saw_import = false;

  // Whether Open leads to the viewer or to Import PDF, neither comes up: the box does.
  for (const bool viewer_on : {true, false}) {
    patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), viewer_on);
    const QString no_content = open_failed_text(window, placeholder);
    CHECK(no_content.startsWith(QDir::toNativeSeparators(placeholder)));
    CHECK(no_content.contains(QStringLiteral("saved without PDF content")));
    CHECK(no_content.contains(QStringLiteral("Create PDF Compatible File")));
    const QString old = open_failed_text(window, postscript);
    CHECK(old.startsWith(QDir::toNativeSeparators(postscript)));
    CHECK(old.contains(QStringLiteral("Illustrator 8 or older")));
    CHECK(old.contains(QStringLiteral("PostScript")));
    CHECK(window.findChild<PdfViewerWindow*>() == nullptr);
    CHECK(find_top_level_dialog(QStringLiteral("pdfImportDialog")) == nullptr);
    CHECK(MainWindowTestAccess::session_count(window) == sessions_before);
  }

  // An unattended script's app.open fails for both too (the reason goes to the log), and
  // never imports the note page.
  const auto js_path = [](const QString& path) { return QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')); };
  CHECK(run_unattended_script(
      window, QStringLiteral("var opened = 0;"
                             "for (var path of ['%1', '%2']) {"
                             "  try { app.open(path); opened += 1; } catch (e) {}"
                             "}"
                             "if (opened !== 0) throw new Error('opened ' + opened);"
                             "console.log('illustrator-unreadable-ok');")
                  .arg(js_path(placeholder), js_path(postscript))));
  CHECK(patchy::test::ui::scripting_support::backlog_contains(window, QStringLiteral("illustrator-unreadable-ok")));
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before);

  // Some other file under the .ai name still opens by its content, with the usual note.
  CHECK(open_failed_text(window, png_as_ai).isEmpty());
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  if (MainWindowTestAccess::session_count(window) == sessions_before + 1) {
    CHECK(MainWindowTestAccess::document(window).width() == 8);
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("PNG")));
  }

  // And the note page named .pdf goes to Import PDF like any PDF.
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_import](QDialog& dialog) {
    saw_import = true;
    dialog.reject();
  });
  MainWindowTestAccess::open_document_path_as_user(window, as_pdf);
  CHECK(saw_import);
}

// Issue 778's file under the name it had before its reporter renamed it: Stamp.ai, an
// Illustrator 9 file from 2000. It reaches Import PDF and imports as editable layers exactly
// as the .pdf copy does (ui_pdf_local_stamp_editable_import_matches_flattened_if_available).
void ui_pdf_local_stamp_ai_imports_like_the_pdf_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  const auto dir =
      patchy::ui::to_qstring(std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"illustrator-stamp")));
  const QString stamp = QDir(dir).filePath(QStringLiteral("Stamp.ai"));
  CHECK(QFile::copy(patchy::ui::to_qstring(fixture_path), stamp));

  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_dialog](QDialog& dialog) {
    saw_dialog = true;
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* target = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    auto* thumbnails = dialog.findChild<QTimer*>(QStringLiteral("pdfImportThumbnailTimer"));
    CHECK(mode != nullptr && target != nullptr && resolution != nullptr && import_button != nullptr);
    if (mode == nullptr || target == nullptr || resolution == nullptr || import_button == nullptr) {
      dialog.reject();
      return;
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QStringLiteral("144"));
    if (thumbnails != nullptr) {
      (void)process_events_until([thumbnails] { return !thumbnails->isActive(); }, 10000);
    }
    patchy::test::ui::save_widget_artifact("ui_pdf_local_stamp_ai_import_dialog", dialog);
    import_button->click();
  });
  MainWindowTestAccess::open_document_path_as_user(window, stamp);
  CHECK(saw_dialog);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 1) {
    return;
  }
  const auto& opened = std::as_const(MainWindowTestAccess::document(window));
  CHECK(opened.width() == 1584 && opened.height() == 1224);
  int text_layers = 0;
  int images = 0;
  bool saw_trademark_line = false;
  for (const auto& layer : opened.layers()) {
    if (patchy::layer_is_text(layer)) {
      ++text_layers;
      saw_trademark_line =
          saw_trademark_line ||
          layer.metadata().at(patchy::kLayerMetadataText).find("Adobe, and Illustrator are either registered") == 0;
    } else if (patchy::layer_is_smart_object(layer)) {
      ++images;
    }
  }
  // 15 text layers: the ten letters of "RÉPUBLIQUE", each a point text of its own at its
  // own height, are one layer with baseline shifts (issue 778, round 4), and the two legal notes are one
  // paragraph each (issue 859).
  CHECK(text_layers == 15);
  CHECK(images == 3);
  CHECK(saw_trademark_line);
  CHECK(QFileInfo(MainWindowTestAccess::active_session_path(window)) == QFileInfo(stamp));
  QApplication::processEvents();
  CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral("named .ai")));
}

// --- The Illustrator battery (GitHub issue 778) --------------------------------------------
//
// local-test-fixtures/illustrator holds .ai files saved by Illustrator itself through every
// save option and kind of content, with Illustrator's own PNG of each artboard in
// reference/ (its README says how each was made; none is committed). Every file goes through
// what a user gets: the message for the two kinds Patchy does not read, or Import PDF
// flattened and editable, compared with the reference.

struct BatteryDifference {
  double mean{0.0};        // mean absolute difference per channel, 0..255
  double far_fraction{0.0};  // share of pixels with a channel more than 64 off
  bool comparable{false};
};

BatteryDifference battery_difference(const QImage& reference, const QImage& candidate) {
  BatteryDifference result;
  if (reference.isNull() || candidate.isNull() || std::abs(reference.width() - candidate.width()) > 2 ||
      std::abs(reference.height() - candidate.height()) > 2) {
    return result;
  }
  const QImage a = reference.convertToFormat(QImage::Format_RGB32);
  const QImage b = candidate.convertToFormat(QImage::Format_RGB32);
  const int width = std::min(a.width(), b.width());
  const int height = std::min(a.height(), b.height());
  double total = 0.0;
  qint64 far = 0;
  for (int y = 0; y < height; ++y) {
    const auto* row_a = reinterpret_cast<const QRgb*>(a.constScanLine(y));
    const auto* row_b = reinterpret_cast<const QRgb*>(b.constScanLine(y));
    for (int x = 0; x < width; ++x) {
      const int dr = std::abs(qRed(row_a[x]) - qRed(row_b[x]));
      const int dg = std::abs(qGreen(row_a[x]) - qGreen(row_b[x]));
      const int db = std::abs(qBlue(row_a[x]) - qBlue(row_b[x]));
      total += dr + dg + db;
      far += std::max({dr, dg, db}) > 64 ? 1 : 0;
    }
  }
  const double pixels = static_cast<double>(width) * height;
  result.mean = pixels > 0.0 ? total / (pixels * 3.0) : 0.0;
  result.far_fraction = pixels > 0.0 ? static_cast<double>(far) / pixels : 0.0;
  result.comparable = true;
  return result;
}

// What the battery reads off an import besides its picture.
struct BatteryDetails {
  QStringList texts;  // every text layer's text, bottom to top, all pages
  int masks{0};       // layers and folders with a layer mask
};

// Imports every page of `path` through the Import PDF dialog, one document per page, and
// returns each page's composite over white. `psd_path`, when given, receives the first page
// as a layered PSD.
std::vector<QImage> battery_import(const QString& path, const QString& mode_name, int ppi, QStringList& notes,
                                   QStringList& layer_counts, BatteryDetails* details = nullptr,
                                   const QString& psd_path = QString()) {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_dialog, mode_name, ppi](QDialog& dialog) {
    saw_dialog = true;
    auto* pages = dialog.findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* target = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    if (pages == nullptr || mode == nullptr || target == nullptr || resolution == nullptr ||
        import_button == nullptr) {
      dialog.reject();
      return;
    }
    pages->selectAll();
    mode->setCurrentIndex(std::max(0, mode->findData(mode_name)));
    target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QString::number(ppi));
    if (auto* paper = dialog.findChild<QCheckBox*>(QStringLiteral("pdfImportWhiteBackgroundCheck"))) {
      paper->setChecked(true);
    }
    if (auto* trim = dialog.findChild<QCheckBox*>(QStringLiteral("pdfImportTrimCheck"))) {
      trim->setChecked(false);
    }
    import_button->click();
  });
  MainWindowTestAccess::open_document_path_as_user(window, path);
  std::vector<QImage> pages;
  if (!saw_dialog) {
    return pages;
  }
  QApplication::processEvents();
  notes = MainWindowTestAccess::active_session_import_notes(window);
  for (auto index = sessions_before; index < MainWindowTestAccess::session_count(window); ++index) {
    const auto& document = std::as_const(MainWindowTestAccess::session_document(window, index));
    int shapes = 0;
    int texts = 0;
    int images = 0;
    int folders = 0;
    int others = 0;
    const auto count = [&](const auto& self, const std::vector<patchy::Layer>& layers) -> void {
      for (const auto& layer : layers) {
        if (details != nullptr) {
          details->masks += layer.mask().has_value() ? 1 : 0;
          if (patchy::layer_is_text(layer)) {
            const auto found = layer.metadata().find(patchy::kLayerMetadataText);
            details->texts << (found != layer.metadata().end() ? QString::fromStdString(found->second) : QString());
          }
        }
        if (layer.kind() == patchy::LayerKind::Group) {
          ++folders;
          self(self, layer.children());
        } else if (patchy::layer_is_text(layer)) {
          ++texts;
        } else if (patchy::layer_is_smart_object(layer)) {
          ++images;
        } else if (patchy::layer_is_vector_shape(layer)) {
          ++shapes;
        } else {
          ++others;
        }
      }
    };
    count(count, document.layers());
    layer_counts.push_back(QStringLiteral("%1s/%2t/%3i/%4f/%5o").arg(shapes).arg(texts).arg(images).arg(folders).arg(others));
    pages.push_back(patchy::ui::qimage_from_document(document, false).convertToFormat(QImage::Format_RGB32));
    if (!psd_path.isEmpty() && index == sessions_before) {
      patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(psd_path));
    }
  }
  return pages;
}

// One line per layer, folders indented: what a PSD save and open must give back.
QStringList layer_tree_lines(const std::vector<patchy::Layer>& layers, int depth = 0) {
  QStringList lines;
  for (const auto& layer : layers) {
    const char* kind = layer.kind() == patchy::LayerKind::Group ? "folder"
                       : patchy::layer_is_text(layer)           ? "text"
                       : patchy::layer_is_smart_object(layer)   ? "image"
                       : patchy::layer_is_vector_shape(layer)   ? "shape"
                                                                : "pixel";
    QString line = QStringLiteral("%1%2 \"%3\" blend %4 opacity %5")
                       .arg(QString(depth * 2, QLatin1Char(' ')), QString::fromLatin1(kind),
                            QString::fromStdString(layer.name()))
                       .arg(static_cast<int>(layer.blend_mode()))
                       .arg(std::lround(static_cast<double>(layer.opacity()) * 100.0));
    if (const auto& mask = layer.mask(); mask.has_value()) {
      line += QStringLiteral(" mask %1,%2 %3x%4 default %5")
                  .arg(mask->bounds.x)
                  .arg(mask->bounds.y)
                  .arg(mask->bounds.width)
                  .arg(mask->bounds.height)
                  .arg(mask->default_color);
    }
    if (layer.vector_mask() != nullptr) {
      line += QStringLiteral(" vector-mask");
    }
    lines << line;
    if (layer.kind() == patchy::LayerKind::Group) {
      lines << layer_tree_lines(layer.children(), depth + 1);
    }
  }
  return lines;
}

// Issue 828: the editable import of Stamp.ai, saved as a PSD and opened again. Most of its
// layers are shapes under a clip (the stamps that run off the grey band are cut by one), and
// three are images. The save keeps every clip and every image as what it was, so the list
// of layers and the page read the same after the open. The PSD and both layer lists stay
// in the artifact folder; whether Photoshop opens that file is a COM run
// (docs/pdf-import.md).
void ui_pdf_local_stamp_ai_psd_save_keeps_masks_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showPsdWarningsAndInfo"), false);
  const auto dir =
      patchy::ui::to_qstring(std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"illustrator-stamp-psd")));
  const QString stamp = QDir(dir).filePath(QStringLiteral("Stamp.ai"));
  const QString psd = QDir(dir).filePath(QStringLiteral("Stamp.psd"));
  CHECK(QFile::copy(patchy::ui::to_qstring(fixture_path), stamp));

  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("pdfImportDialog"), [&saw_dialog](QDialog& dialog) {
    saw_dialog = true;
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* target = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    CHECK(mode != nullptr && target != nullptr && resolution != nullptr && import_button != nullptr);
    if (mode == nullptr || target == nullptr || resolution == nullptr || import_button == nullptr) {
      dialog.reject();
      return;
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QStringLiteral("144"));
    import_button->click();
  });
  MainWindowTestAccess::open_document_path_as_user(window, stamp);
  CHECK(saw_dialog);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 1);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 1) {
    return;
  }
  const auto write_lines = [&dir](const QString& name, const QStringList& lines) {
    (void)write_file(QDir(dir).filePath(name), lines.join(QLatin1Char('\n')).toUtf8());
  };
  QStringList imported_lines;
  QImage imported_picture;
  {
    const auto& imported = std::as_const(MainWindowTestAccess::document(window));
    imported_lines = layer_tree_lines(imported.layers());
    imported_picture = patchy::ui::qimage_from_document(imported, false).convertToFormat(QImage::Format_RGB32);
  }
  write_lines(QStringLiteral("imported-layers.txt"), imported_lines);
  CHECK(imported_picture.save(QDir(dir).filePath(QStringLiteral("imported.png"))));
  const auto masked = [](const QStringList& lines) {
    return lines.filter(QStringLiteral(" mask ")).size() + lines.filter(QStringLiteral(" vector-mask")).size();
  };

  CHECK(MainWindowTestAccess::save_document_to_path(window, psd));
  CHECK(QFileInfo(psd).size() > 0);
  MainWindowTestAccess::open_document_path(window, psd);
  CHECK(MainWindowTestAccess::session_count(window) == sessions_before + 2);
  if (MainWindowTestAccess::session_count(window) != sessions_before + 2) {
    return;
  }
  const auto& reopened = std::as_const(MainWindowTestAccess::session_document(window, sessions_before + 1));
  const QStringList reopened_lines = layer_tree_lines(reopened.layers());
  write_lines(QStringLiteral("reopened-layers.txt"), reopened_lines);
  const QImage reopened_picture =
      patchy::ui::qimage_from_document(reopened, false).convertToFormat(QImage::Format_RGB32);
  CHECK(reopened_picture.save(QDir(dir).filePath(QStringLiteral("reopened.png"))));

  std::printf("  masks: imported %d, reopened %d; layers: imported %d, reopened %d\n",
              static_cast<int>(masked(imported_lines)), static_cast<int>(masked(reopened_lines)),
              static_cast<int>(imported_lines.size()), static_cast<int>(reopened_lines.size()));
  int differing = 0;
  for (qsizetype index = 0; index < std::min(imported_lines.size(), reopened_lines.size()); ++index) {
    if (imported_lines[index] != reopened_lines[index]) {
      if (++differing <= 12) {
        std::printf("  layer %d\n    imported: %s\n    reopened: %s\n", static_cast<int>(index),
                    qPrintable(imported_lines[index]), qPrintable(reopened_lines[index]));
      }
    }
  }
  const auto difference = battery_difference(imported_picture, reopened_picture);
  std::printf("  reopened against imported: mean %.3f, far %.5f\n", difference.mean, difference.far_fraction);
  std::fflush(stdout);
  CHECK(masked(reopened_lines) == masked(imported_lines));
  CHECK(reopened_lines.size() == imported_lines.size());
  CHECK(differing == 0);
  // The page looks the same: the masks cut what they cut before the save.
  CHECK(difference.comparable);
  CHECK(difference.mean < 0.5);
  CHECK(difference.far_fraction < 0.001);
}

// Issue 831: the editable import of Stamp.ai saved as a PDF through Save As and PDF Options,
// once with "Keep layers as editable objects" and once without, and both files opened again
// as editable layers. Twelve of its layers blend in a mode of their own (Multiply, Overlay,
// Hard Light, Exclusion); they are written as PDF transparency groups, so the shapes and the
// text come back as shapes and text with those modes, where the flat save comes back as one
// picture. The files, the layer lists and the pictures stay in the artifact folder.
void ui_pdf_local_stamp_ai_pdf_save_keeps_layers_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  SettingsValueRestorer editable_setting(QStringLiteral("exportOptions/multiPagePdfEditableLayers"));
  SettingsValueRestorer source_setting(QStringLiteral("exportOptions/multiPagePdfSource"));
  SettingsValueRestorer quality_setting(QStringLiteral("saveOptions/pdfImageQuality"));
  SettingsValueRestorer compression_setting(QStringLiteral("saveOptions/pdfImageCompression"));
  SettingsValueRestorer preset_setting(QStringLiteral("saveOptions/pdfPreset"));
  SettingsValueRestorer downsample_setting(QStringLiteral("saveOptions/pdfDownsamplePpi"));
  SettingsValueRestorer lossless_setting(QStringLiteral("saveOptions/pdfLossless"));
  SettingsValueRestorer export_notes_setting(QStringLiteral("saveOptions/pdfShowExportNotes"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showPsdWarningsAndInfo"), false);
  patchy::ui::app_settings().setValue(QStringLiteral("saveOptions/pdfShowExportNotes"), false);
  const QString dir = QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/stamp-pdf-831"));
  CHECK(QDir().mkpath(dir));
  const QString stamp = QDir(dir).filePath(QStringLiteral("Stamp.ai"));
  QFile::remove(stamp);
  CHECK(QFile::copy(patchy::ui::to_qstring(fixture_path), stamp));

  patchy::ui::MainWindow window;
  show_window(window);
  // Opens `path` through Import PDF as editable layers; the new session's index, or nothing.
  const auto import_editable = [&window](const QString& path,
                                         const QString& pages_become =
                                             QStringLiteral("documents")) -> std::optional<std::size_t> {
    const auto sessions_before = MainWindowTestAccess::session_count(window);
    when_dialog_visible(QStringLiteral("pdfImportDialog"), [pages_become](QDialog& dialog) {
      auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
      auto* target = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
      auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
      auto* import_button = dialog.findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
      CHECK(mode != nullptr && target != nullptr && resolution != nullptr && import_button != nullptr);
      if (mode == nullptr || target == nullptr || resolution == nullptr || import_button == nullptr) {
        dialog.reject();
        return;
      }
      mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
      target->setCurrentIndex(std::max(0, target->findData(pages_become)));
      resolution->setCurrentText(QStringLiteral("144"));
      import_button->click();
    });
    MainWindowTestAccess::open_document_path_as_user(window, path);
    QApplication::processEvents();
    if (MainWindowTestAccess::session_count(window) != sessions_before + 1) {
      return std::nullopt;
    }
    return sessions_before;
  };
  const auto write_lines = [&dir](const QString& name, const QStringList& lines) {
    (void)write_file(QDir(dir).filePath(name), lines.join(QLatin1Char('\n')).toUtf8());
  };
  struct Counts {
    int shapes{0};
    int texts{0};
    int images{0};
    int folders{0};
    int pixels{0};
    int blended{0};  // layers and folders in a mode other than Normal and Pass Through
    int masked{0};
  };
  const auto count = [](const std::vector<patchy::Layer>& layers) {
    Counts counts;
    const auto visit = [&counts](const auto& self, const std::vector<patchy::Layer>& siblings) -> void {
      for (const auto& layer : siblings) {
        counts.blended += layer.blend_mode() != patchy::BlendMode::Normal &&
                                  layer.blend_mode() != patchy::BlendMode::PassThrough
                              ? 1
                              : 0;
        counts.masked += layer.mask().has_value() ? 1 : 0;
        if (layer.kind() == patchy::LayerKind::Group) {
          ++counts.folders;
          self(self, layer.children());
        } else if (patchy::layer_is_text(layer)) {
          ++counts.texts;
        } else if (patchy::layer_is_smart_object(layer)) {
          ++counts.images;
        } else if (patchy::layer_is_vector_shape(layer)) {
          ++counts.shapes;
        } else {
          ++counts.pixels;
        }
      }
    };
    visit(visit, layers);
    return counts;
  };
  const auto print = [](const char* what, const Counts& counts) {
    std::printf("  %s: %d shapes, %d text, %d images, %d folders, %d pixel layers; %d blended, %d masked\n", what,
                counts.shapes, counts.texts, counts.images, counts.folders, counts.pixels, counts.blended,
                counts.masked);
    std::fflush(stdout);
  };

  const auto imported_session = import_editable(stamp);
  CHECK(imported_session.has_value());
  if (!imported_session.has_value()) {
    return;
  }
  Counts imported_counts;
  QImage imported_picture;
  int flattened_notes = 0;  // layers the writer says it saved as images
  {
    const auto& imported = std::as_const(MainWindowTestAccess::document(window));
    imported_counts = count(imported.layers());
    write_lines(QStringLiteral("imported-layers.txt"), layer_tree_lines(imported.layers()));
    imported_picture = patchy::ui::qimage_from_document(imported, false).convertToFormat(QImage::Format_RGB32);
    CHECK(imported_picture.save(QDir(dir).filePath(QStringLiteral("imported.png"))));
    // What the writer reports for this document, whatever the dialogs show of it.
    std::vector<std::string> notices;
    patchy::ui::write_pdf_document_file(imported, QDir(dir).filePath(QStringLiteral("direct-editable.pdf")),
                                        patchy::ui::PdfExportOptions{true, true}, &notices);
    QStringList notice_lines;
    for (const auto& notice : notices) {
      notice_lines << QString::fromStdString(notice);
      flattened_notes += notice.find("was flattened to an image") != std::string::npos ? 1 : 0;
      CHECK(notice.find("Merged into one") == std::string::npos);  // no blend mode merges the page any more
    }
    write_lines(QStringLiteral("editable-notices.txt"), notice_lines);
    std::printf("  writer notices: %d\n", static_cast<int>(notices.size()));
  }
  print("imported", imported_counts);

  // Save As, the file name, then PDF Options with the editable check on or off.
  const auto save_as_pdf = [&window, &dir](const QString& name, bool editable) {
    const QString path = QDir(dir).filePath(name);
    QFile::remove(path);
    auto seen = std::make_shared<bool>(false);
    patchy::test::ui::accept_save_file_dialog_then(QStringLiteral("saveAsFileDialog"), path, [seen, editable] {
      auto* dialog = find_top_level_dialog(QStringLiteral("multiPagePdfExportDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* check = dialog->findChild<QCheckBox*>(QStringLiteral("multiPagePdfEditableCheck"));
      auto* canvas = dialog->findChild<QRadioButton*>(QStringLiteral("multiPagePdfCanvasRadio"));
      auto* preset = dialog->findChild<QComboBox*>(QStringLiteral("multiPagePdfPresetCombo"));
      auto* compression = dialog->findChild<QComboBox*>(QStringLiteral("multiPagePdfCompressionCombo"));
      auto* save = dialog->findChild<QPushButton*>(QStringLiteral("multiPagePdfExportButton"));
      CHECK(check != nullptr && canvas != nullptr && preset != nullptr && compression != nullptr && save != nullptr);
      if (check == nullptr || canvas == nullptr || preset == nullptr || compression == nullptr || save == nullptr) {
        dialog->reject();
        return;
      }
      CHECK(check->isVisible());
      check->setChecked(editable);
      canvas->setChecked(true);
      preset->setCurrentIndex(std::max(0, preset->findData(QStringLiteral("custom"))));
      compression->setCurrentIndex(std::max(0, compression->findData(QStringLiteral("zip"))));
      QApplication::processEvents();
      *seen = true;
      save->click();
    });
    patchy::test::ui::require_action(window, "fileSaveAsAction")->trigger();
    QApplication::processEvents();
    CHECK(*seen);
    CHECK(QFileInfo(path).size() > 0);
    std::printf("  saved %s (%s): %lld bytes; status: %s\n", qPrintable(name), editable ? "editable" : "flat",
                static_cast<long long>(QFileInfo(path).size()),
                qPrintable(window.statusBar()->currentMessage().left(300)));
    std::fflush(stdout);
    return path;
  };
  // The notes window stays off: it opens only for a substituted font, which depends on the
  // host's fonts (the status line printed above names every notice).
  const QString editable_pdf = save_as_pdf(QStringLiteral("Stamp-editable.pdf"), true);
  const QString flat_pdf = save_as_pdf(QStringLiteral("Stamp-flat.pdf"), false);

  const auto reopen = [&](const QString& path, const QString& label, Counts& counts, QImage& picture) {
    const auto session = import_editable(path);
    CHECK(session.has_value());
    if (!session.has_value()) {
      return;
    }
    const auto& reopened = std::as_const(MainWindowTestAccess::session_document(window, *session));
    counts = count(reopened.layers());
    write_lines(label + QStringLiteral("-layers.txt"), layer_tree_lines(reopened.layers()));
    picture = patchy::ui::qimage_from_document(reopened, false).convertToFormat(QImage::Format_RGB32);
    CHECK(picture.save(QDir(dir).filePath(label + QStringLiteral(".png"))));
    // The window as a user sees it after the open: the page and its Layers panel.
    window.resize(1500, 950);
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("ui_pdf_stamp_831_" + label.toStdString(), window);
  };
  Counts editable_counts;
  Counts flat_counts;
  QImage editable_picture;
  QImage flat_picture;
  reopen(editable_pdf, QStringLiteral("reopened-editable"), editable_counts, editable_picture);
  reopen(flat_pdf, QStringLiteral("reopened-flat"), flat_counts, flat_picture);
  print("reopened, saved with editable layers", editable_counts);
  print("reopened, saved flat", flat_counts);
  const auto editable_difference = battery_difference(imported_picture, editable_picture);
  const auto flat_difference = battery_difference(imported_picture, flat_picture);
  std::printf("  editable against imported: mean %.3f, far %.5f; flat against imported: mean %.3f, far %.5f\n",
              editable_difference.mean, editable_difference.far_fraction, flat_difference.mean,
              flat_difference.far_fraction);
  std::fflush(stdout);

  // The report's own document: the page imported as a layer folder ("Layers in one
  // document"), saved as one page of the whole canvas. The folder is Pass Through, so a
  // blend mode inside it used to make the whole folder one picture.
  const QString stamp_folder = QDir(dir).filePath(QStringLiteral("Stamp-folder.ai"));
  QFile::remove(stamp_folder);
  CHECK(QFile::copy(patchy::ui::to_qstring(fixture_path), stamp_folder));
  const auto folder_session = import_editable(stamp_folder, QStringLiteral("layers"));
  CHECK(folder_session.has_value());
  if (!folder_session.has_value()) {
    return;
  }
  const Counts folder_counts = count(std::as_const(MainWindowTestAccess::document(window)).layers());
  print("imported as a page folder", folder_counts);
  const QString folder_pdf = save_as_pdf(QStringLiteral("Stamp-folder-editable.pdf"), true);
  Counts folder_reopened_counts;
  QImage folder_picture;
  reopen(folder_pdf, QStringLiteral("reopened-folder-editable"), folder_reopened_counts, folder_picture);
  print("reopened, page folder saved with editable layers", folder_reopened_counts);
  const auto folder_difference = battery_difference(imported_picture, folder_picture);
  std::printf("  page folder, editable against imported: mean %.3f, far %.5f\n", folder_difference.mean,
              folder_difference.far_fraction);
  std::fflush(stdout);
  // The flat save is one picture of the page (over the import's white Background).
  CHECK(flat_counts.shapes == 0 && flat_counts.texts == 0 && flat_counts.images == 1);
  CHECK(flat_difference.comparable && flat_difference.mean < 1.0);
  // The editable save keeps every shape a shape and the pictures pictures; the twelve
  // blended layers keep their modes.
  CHECK(editable_counts.shapes >= imported_counts.shapes);
  CHECK(editable_counts.texts >= 1);
  // The pictures are the three images plus the shapes the notes name (strokes PDF export
  // cannot keep as paths), each its own image, never a merged page.
  CHECK(flattened_notes < 10);
  CHECK(editable_counts.images <= imported_counts.images + imported_counts.pixels + flattened_notes);
  CHECK(imported_counts.blended == 12);
  CHECK(editable_counts.blended == imported_counts.blended);
  CHECK(editable_difference.comparable);
  CHECK(editable_difference.mean < 2.0);
  CHECK(editable_difference.far_fraction < 0.01);
  // Where nested clips meet (vector masks of Intersect groups): the two arrow buttons and
  // the RÉPUBLIQUE stamp, at 144 ppi. One even-odd clip made the buttons 1 px rings.
  for (const QRect area : {QRect(222, 690, 70, 41), QRect(1291, 690, 70, 41), QRect(672, 476, 168, 156)}) {
    const auto local = battery_difference(imported_picture.copy(area), editable_picture.copy(area));
    std::printf("  area %d,%d %dx%d: mean %.3f, far %.5f\n", area.x(), area.y(), area.width(), area.height(),
                local.mean, local.far_fraction);
    CHECK(local.comparable && local.mean < 8.0 && local.far_fraction < 0.03);
  }
  // And from the page folder the same.
  CHECK(folder_counts.folders == 1 && folder_counts.shapes == imported_counts.shapes);
  CHECK(folder_reopened_counts.shapes >= imported_counts.shapes);
  CHECK(folder_reopened_counts.blended == imported_counts.blended);
  CHECK(folder_difference.comparable && folder_difference.mean < 2.0);
}

// Text in a font with no Unicode table (a composite font of Adobe's Japan1 collection, the
// way Illustrator writes Kozuka Gothic) comes in as editable text: the reader asks the PDF
// library what the glyphs read as (docs/pdf-import-fonts.md). A made-up file whose font is
// not embedded; horizontal text, then vertical text, which is one layer per character.
void ui_pdf_import_asks_the_pdf_library_for_text_without_a_unicode_table() {
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer trim_setting(QStringLiteral("imports/pdfTrimToContent"));
  SettingsValueRestorer paper_setting(QStringLiteral("imports/pdfWhiteBackground"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  const std::string content = "BT /F1 24 Tf 1 0 0 1 30 150 Tm <0CD40E8A07A0> Tj 1 0 0 1 30 100 Tm <00310042> Tj ET "
                              "BT /F2 24 Tf 1 0 0 1 200 180 Tm <037703C203A9> Tj ET";
  const std::string descendant = "<</Type/Font/Subtype/CIDFontType0/BaseFont/KozGoPr6N-Regular"
                                 "/CIDSystemInfo<</Registry(Adobe)/Ordering(Japan1)/Supplement 7>>/DW 1000"
                                 "/DW2[880 -1000]/W[49[570]66[517]]/FontDescriptor 8 0 R>>";
  const QString path = write_file(
      QDir::current().filePath(QStringLiteral("test-artifacts/ui_pdf_import_unmapped_cjk.pdf")),
      pdf_from_objects(
          {"<</Type/Catalog/Pages 2 0 R>>", "<</Type/Pages/Kids[3 0 R]/Count 1>>",
           "<</Type/Page/Parent 2 0 R/MediaBox[0 0 300 200]/Contents 4 0 R"
           "/Resources<</Font<</F1 5 0 R/F2 6 0 R>>>>>>",
           "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
           "<</Type/Font/Subtype/Type0/BaseFont/KozGoPr6N-Regular/Encoding/Identity-H/DescendantFonts[7 0 R]>>",
           "<</Type/Font/Subtype/Type0/BaseFont/KozGoPr6N-Regular/Encoding/Identity-V/DescendantFonts[7 0 R]>>",
           descendant,
           "<</Type/FontDescriptor/FontName/KozGoPr6N-Regular/Flags 4/FontBBox[-100 -120 1000 880]/ItalicAngle 0"
           "/Ascent 880/Descent -120/CapHeight 740/StemV 80>>"}));
  QStringList notes;
  QStringList layers;
  BatteryDetails details;
  const auto pages = battery_import(path, QStringLiteral("editable"), 144, notes, layers, &details);
  CHECK(pages.size() == 1);
  const auto text = [](const char* utf8) { return QString::fromUtf8(utf8); };
  CHECK(details.texts.contains(text("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E")));  // day, book, word
  CHECK(details.texts.contains(QStringLiteral("Pa")));
  // The vertical run below is recovered only when the PDF library itself reads it. Qt 6.8.3's
  // PDFium does; Qt 6.11.3's and 6.12.1's (the Flatpak's) read no text from this vertical run,
  // so the import has no answer to learn from
  // (docs/pdf-import-fonts.md). Then the horizontal runs above are the only text, and the
  // notice names the font whose vertical text stayed unrecovered.
  QPdfDocument library;
  CHECK(library.load(path) == QPdfDocument::Error::None);
  if (!library.getAllText(0).text().contains(text("\xE3\x81\xAE"))) {
    std::cout << "  this Qt PDF (" << qVersion() << ") reads no vertical text from a font without a Unicode table;"
              << " vertical checks left out\n";
    CHECK(details.texts.size() == 2);
    CHECK(std::any_of(notes.cbegin(), notes.cend(), [](const QString& note) {
      return note.contains(QStringLiteral("no Unicode mapping")) && note.contains(QStringLiteral("KozGoPr6N-Regular"));
    }));
    return;
  }
  // Hiragana no, katakana te and ki, each its own layer down the page.
  CHECK(details.texts.count(text("\xE3\x81\xAE")) == 1);
  CHECK(details.texts.count(text("\xE3\x83\x86")) == 1);
  CHECK(details.texts.count(text("\xE3\x82\xAD")) == 1);
  CHECK(details.texts.size() == 5);
  CHECK(std::none_of(notes.cbegin(), notes.cend(),
                     [](const QString& note) { return note.contains(QStringLiteral("no Unicode mapping")); }));
  if (!pages.empty()) {
    pages.front().save(QStringLiteral("test-artifacts/ui_pdf_import_unmapped_cjk.png"));
  }
}

void ui_illustrator_local_battery_matches_references_if_available() {
  const auto fixture_dir = patchy::test::local_fixtures_root() / "illustrator";
  patchy::test::skip_unless_exists(fixture_dir / "basic-current.ai");
  SettingsValueRestorer viewer_setting(QStringLiteral("imports/pdfOpenInViewer"));
  SettingsValueRestorer mode_setting(QStringLiteral("imports/pdfMode"));
  SettingsValueRestorer target_setting(QStringLiteral("imports/pdfPagesTarget"));
  SettingsValueRestorer resolution_setting(QStringLiteral("imports/pdfResolution"));
  SettingsValueRestorer trim_setting(QStringLiteral("imports/pdfTrimToContent"));
  SettingsValueRestorer paper_setting(QStringLiteral("imports/pdfWhiteBackground"));
  SettingsValueRestorer recent_setting(QStringLiteral("recentFiles"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/pdfOpenInViewer"), false);
  const QDir fixtures(patchy::ui::to_qstring(fixture_dir));
  const QDir references(fixtures.filePath(QStringLiteral("reference")));
  QDir().mkpath(QStringLiteral("test-artifacts/illustrator-battery"));
  QFile report(QStringLiteral("test-artifacts/illustrator-battery/report.tsv"));
  CHECK(report.open(QIODevice::WriteOnly | QIODevice::Truncate));
  report.write("file\tkind\tpages\treference pages\timages\tflattened mean/far\teditable mean/far\teditable layers"
               "\tmasks\tnotes\ttext layers\n");

  const auto reference_names = references.entryList({QStringLiteral("*-ab1.png")}, QDir::Files, QDir::Name);
  int files = 0;
  int pdf_files = 0;
  int unreadable_files = 0;
  for (const auto& name : fixtures.entryList({QStringLiteral("*.ai")}, QDir::Files, QDir::Name)) {
    ++files;
    const QString path = fixtures.filePath(name);
    const QString stem = QFileInfo(name).completeBaseName();
    QByteArray bytes;
    {
      QFile file(path);
      CHECK(file.open(QIODevice::ReadOnly));
      bytes = file.readAll();
    }
    const auto kind = patchy::formats::classify_illustrator_file(std::vector<std::uint8_t>(bytes.cbegin(), bytes.cend()));
    QStringList row{name};

    if (kind == patchy::formats::IllustratorFileKind::PostScript ||
        kind == patchy::formats::IllustratorFileKind::PdfWithoutContent) {
      ++unreadable_files;
      const bool postscript = kind == patchy::formats::IllustratorFileKind::PostScript;
      patchy::ui::MainWindow window;
      show_window(window);
      const auto sessions_before = MainWindowTestAccess::session_count(window);
      const QString message = open_failed_text(window, path);
      CHECK(message.contains(postscript ? QStringLiteral("Illustrator 8 or older")
                                        : QStringLiteral("saved without PDF content")));
      CHECK(MainWindowTestAccess::session_count(window) == sessions_before);
      CHECK(find_top_level_dialog(QStringLiteral("pdfImportDialog")) == nullptr);
      // What the name says the file is: saved without PDF content, or by Illustrator 8 or 3.
      const bool named_without_content = stem.contains(QStringLiteral("nopdf"));
      const bool named_postscript = stem.endsWith(QStringLiteral("-v8")) || stem.endsWith(QStringLiteral("-v3")) ||
                                    stem.endsWith(QStringLiteral("japanese3"));
      CHECK(postscript ? named_postscript : named_without_content);
      row << (postscript ? QStringLiteral("PostScript") : QStringLiteral("no PDF content")) << QStringLiteral("-")
          << QStringLiteral("-") << QStringLiteral("-") << QStringLiteral("-") << QStringLiteral("-")
          << QStringLiteral("-") << QStringLiteral("-") << message.section(QLatin1Char('\n'), -1) << QString();
      report.write(row.join(QLatin1Char('\t')).toUtf8() + "\n");
      continue;
    }
    CHECK(kind == patchy::formats::IllustratorFileKind::Pdf);
    CHECK(!stem.contains(QStringLiteral("nopdf")));
    ++pdf_files;

    // The reference: the longest reference name this file's name starts with ("basic-cs6"
    // is the "basic" document), one PNG per artboard.
    QString reference_stem;
    for (const auto& reference : reference_names) {
      const QString candidate = reference.left(reference.size() - 8);  // "-ab1.png"
      if ((stem == candidate || stem.startsWith(candidate + QLatin1Char('-'))) &&
          candidate.size() > reference_stem.size()) {
        reference_stem = candidate;
      }
    }
    std::vector<QImage> reference_pages;
    for (int page = 1; !reference_stem.isEmpty(); ++page) {
      const QString file = references.filePath(QStringLiteral("%1-ab%2.png").arg(reference_stem).arg(page));
      if (!QFileInfo::exists(file)) {
        break;
      }
      reference_pages.emplace_back(file);
    }

    QPdfDocument pdf;
    CHECK(pdf.load(path) == QPdfDocument::Error::None);
    const int page_count = pdf.pageCount();
    CHECK(page_count >= 1);
    if (!reference_pages.empty()) {
      // Every artboard is a page.
      CHECK(page_count == static_cast<int>(reference_pages.size()));
    }
    // The resolution the reference was exported at.
    int ppi = 144;
    if (!reference_pages.empty() && page_count >= 1 && pdf.pagePointSize(0).width() > 0.0) {
      ppi = std::clamp(
          static_cast<int>(std::lround(72.0 * reference_pages.front().width() / pdf.pagePointSize(0).width())), 12,
          600);
    }
    QString image_error;
    const auto images = patchy::ui::list_pdf_images(path, QString(), &image_error);
    CHECK(images.has_value());

    QStringList flattened_notes;
    QStringList flattened_layers;
    const auto flattened = battery_import(path, QStringLiteral("flatten"), ppi, flattened_notes, flattened_layers);
    QStringList editable_notes;
    QStringList editable_layers;
    BatteryDetails details;
    // The imports with layer masks are saved as PSD too, for an open check in Photoshop.
    const bool masked = stem == QStringLiteral("opacity-mask") || stem == QStringLiteral("fades") ||
                        stem == QStringLiteral("gradients");
    const auto editable = battery_import(
        path, QStringLiteral("editable"), ppi, editable_notes, editable_layers, &details,
        masked ? QStringLiteral("test-artifacts/illustrator-battery/%1-editable.psd").arg(stem) : QString());
    CHECK(static_cast<int>(flattened.size()) == page_count);
    CHECK(static_cast<int>(editable.size()) == page_count);

    QStringList flattened_scores;
    QStringList editable_scores;
    for (std::size_t page = 0; page < flattened.size(); ++page) {
      const QString base =
          QStringLiteral("test-artifacts/illustrator-battery/%1-p%2").arg(stem).arg(page + 1);
      flattened[page].save(base + QStringLiteral("-flattened.png"));
      if (page < editable.size()) {
        editable[page].save(base + QStringLiteral("-editable.png"));
      }
      if (page >= reference_pages.size()) {
        continue;
      }
      const auto flat = battery_difference(reference_pages[page], flattened[page]);
      // Illustrator's render and the page PDFium draws are the same picture: the same
      // size, and nowhere far apart beyond the edges' anti-aliasing. (The mean leaves room
      // for a CMYK file read through another working profile than Illustrator's.)
      CHECK(flat.comparable);
      CHECK(flat.mean < 6.0 && flat.far_fraction < 0.02);
      flattened_scores << QStringLiteral("%1/%2").arg(flat.mean, 0, 'f', 2).arg(flat.far_fraction * 100.0, 0, 'f', 2);
      if (page < editable.size()) {
        const auto edit = battery_difference(reference_pages[page], editable[page]);
        CHECK(edit.comparable);
        editable_scores << QStringLiteral("%1/%2").arg(edit.mean, 0, 'f', 2).arg(edit.far_fraction * 100.0, 0, 'f', 2);
        // The editable import is held to the same picture, with the known gaps named
        // (docs/pdf-import-illustrator.md, "What the Illustrator battery found"): pattern fills come in
        // flat and gradient meshes not at all, a gradient's opacity stops are a soft mask
        // and text is drawn in whatever font the machine has for the name. The offscreen
        // suite has no CJK font at all, so the CJK files are judged by their text below, not
        // by the picture.
        double far_limit = 0.02;
        if (stem.startsWith(QStringLiteral("patterns")) || stem.startsWith(QStringLiteral("mesh")) ||
            stem.startsWith(QStringLiteral("cjk"))) {
          far_limit = 1.0;
        } else if (stem.startsWith(QStringLiteral("text")) || stem == QStringLiteral("opacity-mask")) {
          far_limit = 0.05;  // opacity-mask.ai has one line of text under a mask
        }
        CHECK(edit.far_fraction < far_limit);
        // Illustrator's references convert untagged CMYK through U.S. Web Coated (SWOP), and so
        // does Patchy's Automatic working space where Adobe software installed that profile.
        // Elsewhere Automatic is the bundled ISO Coated v2 (docs/cmyk.md), which moves every
        // ink a few levels: cmyk-spot.ai measures 6.04 there with the same shapes (0.06% far).
        const bool other_cmyk_profile =
            stem.startsWith(QStringLiteral("cmyk")) && patchy::automatic_cmyk_profile_path().empty();
        if (far_limit < 0.05) {
          CHECK(edit.mean < (other_cmyk_profile ? 10.0 : 6.0));
        }
      }
    }
    const QString all_text = details.texts.join(QLatin1Char('\n'));
    const bool soft_mask_notice =
        std::any_of(editable_notes.cbegin(), editable_notes.cend(),
                    [](const QString& note) { return note.contains(QStringLiteral("soft mask")); });
    const bool unmapped_notice =
        std::any_of(editable_notes.cbegin(), editable_notes.cend(),
                    [](const QString& note) { return note.contains(QStringLiteral("no Unicode mapping")); });
    QString shown_text = details.texts.join(QStringLiteral(" / "));
    if (shown_text.size() > 400) {
      shown_text = shown_text.left(400) + QStringLiteral("...");
    }
    row << QStringLiteral("PDF") << QString::number(page_count) << QString::number(reference_pages.size())
        << QString::number(images.has_value() ? images->size() : 0) << flattened_scores.join(QLatin1Char(' '))
        << editable_scores.join(QLatin1Char(' ')) << editable_layers.join(QLatin1Char(' '))
        << QString::number(details.masks)
        << (QStringList() << flattened_notes << editable_notes).join(QStringLiteral(" | ")) << shown_text;
    report.write(row.join(QLatin1Char('\t')).toUtf8() + "\n");
    report.flush();
    // The row is written first: a failing check below ends the test, and the report should
    // still say what this file gave.
    if (stem == QStringLiteral("cjk-text")) {
      // Ten lines, five of them in Adobe's own CJK fonts, which carry no Unicode table: every
      // line reads the same once the PDF library says what those glyphs are.
      CHECK(all_text.count(QString::fromUtf8("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E")) == 10);
      CHECK(all_text.count(QStringLiteral("Patchy")) == 10);
      CHECK(all_text.count(QString::fromUtf8("\xE4\xB8\xAD\xE6\x96\x87")) == 10);
      CHECK(all_text.count(QString::fromUtf8("\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4")) == 10);
      CHECK(!unmapped_notice);
    } else if (stem == QStringLiteral("cjk-vertical")) {
      // Three vertical lines, one character per text layer, and four horizontal lines.
      CHECK(details.texts.count(QString::fromUtf8("\xE7\xB8\xA6")) == 3);
      CHECK(details.texts.count(QString::fromUtf8("\xE5\xAD\x97")) == 3);
      CHECK(all_text.count(QString::fromUtf8("\xE6\xA8\xAA\xE6\x9B\xB8\xE3\x81\x8D")) == 2);
      CHECK(all_text.contains(QString::fromUtf8("\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4")));
      CHECK(!unmapped_notice);
    } else if (stem == QStringLiteral("opacity-mask")) {
      CHECK(details.masks == 4);  // a group, a group, a text line and a rectangle
      CHECK(!soft_mask_notice);
    } else if (stem == QStringLiteral("fades") || stem == QStringLiteral("gradients")) {
      CHECK(details.masks >= 1);
      CHECK(!soft_mask_notice);
    }
  }
  // The battery as it was made: the save-option matrix and the content documents.
  CHECK(files >= 30);
  CHECK(pdf_files >= 20);
  CHECK(unreadable_files >= 8);
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_viewer_ui_tests() {
  return {
      {"ui_pdf_viewer_opens_pdf_files", ui_pdf_viewer_opens_pdf_files},
      {"ui_illustrator_ai_opens_like_a_pdf", ui_illustrator_ai_opens_like_a_pdf},
      {"ui_illustrator_ai_without_pdf_content_or_postscript_says_so",
       ui_illustrator_ai_without_pdf_content_or_postscript_says_so},
      {"ui_pdf_local_stamp_ai_imports_like_the_pdf_if_available",
       ui_pdf_local_stamp_ai_imports_like_the_pdf_if_available},
      {"ui_pdf_local_stamp_ai_psd_save_keeps_masks_if_available",
       ui_pdf_local_stamp_ai_psd_save_keeps_masks_if_available},
      {"ui_pdf_local_stamp_ai_pdf_save_keeps_layers_if_available",
       ui_pdf_local_stamp_ai_pdf_save_keeps_layers_if_available},
      {"ui_pdf_import_asks_the_pdf_library_for_text_without_a_unicode_table",
       ui_pdf_import_asks_the_pdf_library_for_text_without_a_unicode_table},
      {"ui_illustrator_local_battery_matches_references_if_available",
       ui_illustrator_local_battery_matches_references_if_available},
      {"ui_pdf_viewer_opens_dropped_files", ui_pdf_viewer_opens_dropped_files},
      {"ui_pdf_viewer_open_updates_home_recent_list", ui_pdf_viewer_open_updates_home_recent_list},
      {"ui_pdf_viewer_spreads_and_page_turns", ui_pdf_viewer_spreads_and_page_turns},
      {"ui_pdf_viewer_close_keys_close_only_the_viewer", ui_pdf_viewer_close_keys_close_only_the_viewer},
      {"ui_pdf_viewer_detail_renders_match_the_page", ui_pdf_viewer_detail_renders_match_the_page},
      {"ui_pdf_viewer_find_text_matching_rules", ui_pdf_viewer_find_text_matching_rules},
      {"ui_pdf_viewer_find_text_counts_and_options", ui_pdf_viewer_find_text_counts_and_options},
      {"ui_pdf_viewer_find_text_steps_through_matches", ui_pdf_viewer_find_text_steps_through_matches},
      {"ui_pdf_viewer_find_text_highlights_follow_the_page", ui_pdf_viewer_find_text_highlights_follow_the_page},
      {"ui_pdf_viewer_find_text_keys_work_as_typed", ui_pdf_viewer_find_text_keys_work_as_typed},
      {"ui_pdf_viewer_find_text_reports_no_text_layer", ui_pdf_viewer_find_text_reports_no_text_layer},
      {"ui_pdf_viewer_find_text_sample_document", ui_pdf_viewer_find_text_sample_document},
      {"ui_pdf_book_print_imposes_sheets", ui_pdf_book_print_imposes_sheets},
      {"ui_pdf_book_print_splits_spreads", ui_pdf_book_print_splits_spreads},
      {"ui_pdf_book_print_writes_sheets_pdf", ui_pdf_book_print_writes_sheets_pdf},
      {"ui_pdf_book_print_dialog_follows_choices", ui_pdf_book_print_dialog_follows_choices},
      {"ui_pdf_book_print_flips_through_sheets", ui_pdf_book_print_flips_through_sheets},
      {"ui_pdf_book_print_never_shows_a_stale_sheet", ui_pdf_book_print_never_shows_a_stale_sheet},
      {"ui_pdf_book_print_sheet_field_takes_typing", ui_pdf_book_print_sheet_field_takes_typing},
      {"ui_pdf_book_print_spin_buttons_work", ui_pdf_book_print_spin_buttons_work},
      {"ui_pdf_book_print_preview_zooms_and_pans", ui_pdf_book_print_preview_zooms_and_pans},
      {"ui_pdf_book_print_area_matches_whole_side", ui_pdf_book_print_area_matches_whole_side},
      {"ui_pdf_book_print_two_sided_choice", ui_pdf_book_print_two_sided_choice},
      {"ui_pdf_book_print_checks_the_printer", ui_pdf_book_print_checks_the_printer},
      {"ui_pdf_book_print_warns_before_printing", ui_pdf_book_print_warns_before_printing},
  };
}

#else

std::vector<patchy::test::TestCase> pdf_viewer_ui_tests() {
  return {};
}

#endif
