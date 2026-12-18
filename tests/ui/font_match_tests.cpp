// Find Matching Font (GitHub issue 844, docs/font-matching.md): the installed fonts ranked by how
// closely each draws the typed text like the selected line. The faces come from the open fonts
// in third_party/fonts-web, registered here, so the ranking does not depend on the machine.

#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "ocr/ocr_fake_engine.hpp"
#include "ocr_page_fixture.hpp"
#include "ocr_test_support.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/find_matching_font_dialog.hpp"
#include "ui/font_match_line_picker.hpp"
#include "ui/font_match_text_layer.hpp"
#include "ui/font_matcher.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRegion>
#include <QStatusBar>
#include <QTextEdit>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// A failed check inside a dialog driver is recorded, never thrown (test_harness.hpp).
#define DRIVER_CHECK(expression)                                                                       \
  do {                                                                                                 \
    if (!(expression)) {                                                                               \
      patchy::test::report_failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #expression); \
    }                                                                                                  \
  } while (false)

namespace {

using patchy::test::ui::add_ocr_scan_layer;
using patchy::test::ui::show_window;
using patchy::test::ui::when_dialog_visible;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::FontMatchFace;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

// The open faces the comparisons choose among: serif, sans, condensed, script and display
// designs, two of them metric twins of common system fonts.
const QStringList kFamilies{QStringLiteral("Liberation Serif"), QStringLiteral("Liberation Sans"),
                            QStringLiteral("Liberation Mono"),  QStringLiteral("Carlito"),
                            QStringLiteral("Montserrat"),       QStringLiteral("Oswald"),
                            QStringLiteral("Caveat"),           QStringLiteral("Lobster"),
                            QStringLiteral("Pacifico"),         QStringLiteral("Abril Fatface")};

// Registers the families above once (never removed: see test_fonts.hpp).
void register_open_fonts() {
  static const bool registered = [] {
    const QString root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file :
         {"liberation/LiberationSerif-Regular.ttf", "liberation/LiberationSerif-Bold.ttf",
          "liberation/LiberationSans-Regular.ttf", "liberation/LiberationSans-Bold.ttf",
          "liberation/LiberationMono-Regular.ttf", "carlito/Carlito-Regular.ttf", "carlito/Carlito-Bold.ttf",
          "montserrat/Montserrat-Regular.ttf", "montserrat/Montserrat-Bold.ttf", "oswald/Oswald-Regular.ttf",
          "caveat/Caveat-Regular.ttf", "lobster/Lobster-Regular.ttf", "pacifico/Pacifico-Regular.ttf",
          "abril_fatface/AbrilFatface-Regular.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
}

std::vector<FontMatchFace> open_faces() {
  register_open_fonts();
  auto faces = patchy::ui::font_match_faces();
  std::erase_if(faces, [](const FontMatchFace& face) { return !kFamilies.contains(face.family); });
  return faces;
}

QFont drawing_font(const QString& family, int pixel_size) {
  QFont font = QFontDatabase::font(family, QStringLiteral("Regular"), 12);
  font.setPixelSize(pixel_size);
  return font;
}

// `text` in `family` at `pixel_size`, `ink` on `paper`, with room around it.
QImage draw_text(const QString& text, const QString& family, int pixel_size, QColor ink = Qt::black,
                 QColor paper = Qt::white) {
  const QFont font = drawing_font(family, pixel_size);
  const QFontMetrics metrics(font);
  QImage image(metrics.horizontalAdvance(text) + pixel_size * 2, metrics.height() + pixel_size,
               QImage::Format_RGBA8888);
  image.fill(paper);
  QPainter painter(&image);
  painter.setRenderHint(QPainter::TextAntialiasing);
  painter.setFont(font);
  painter.setPen(ink);
  painter.drawText(pixel_size, pixel_size / 2 + metrics.ascent(), text);
  return image;
}

void ui_font_match_ranks_the_drawn_font_first_at_several_sizes() {
  const auto faces = open_faces();
  CHECK(faces.size() >= static_cast<std::size_t>(kFamilies.size()));
  const std::atomic<bool> cancel{false};
  for (const auto& family : {QStringLiteral("Liberation Serif"), QStringLiteral("Montserrat"),
                             QStringLiteral("Lobster"), QStringLiteral("Oswald")}) {
    for (const int size : {22, 40, 90}) {
      patchy::ui::FontMatchRequest request;
      request.text = QStringLiteral("Grand Opening");
      request.selection = family == QStringLiteral("Oswald")
                              ? draw_text(request.text, family, size, QColor(250, 240, 200), QColor(30, 40, 90))
                              : draw_text(request.text, family, size);
      request.faces = faces;
      request.max_results = 5;
      const auto outcome = patchy::ui::run_font_match(request, cancel);
      CHECK(outcome.error.isEmpty());
      CHECK(!outcome.candidates.empty());
      const auto& best = outcome.candidates.front();
      if (best.family != family) {
        throw std::runtime_error(QStringLiteral("%1 at %2 px: best was %3 %4")
                                     .arg(family)
                                     .arg(size)
                                     .arg(best.family, best.style)
                                     .toStdString());
      }
      CHECK(best.style.compare(QStringLiteral("Regular"), Qt::CaseInsensitive) == 0);
      // The fitted size is the drawn one, within the ink box's rounding.
      CHECK(std::abs(best.pixel_size - size) <= std::max(2.0, size * 0.08));
    }
  }
}

void ui_font_match_skips_fonts_missing_a_character() {
  const auto faces = open_faces();
  const std::atomic<bool> cancel{false};
  patchy::ui::FontMatchRequest request;
  // Hebrew letters: the Liberation families draw them, the display and script faces do not.
  request.text = QStringLiteral("שלום Shalom");
  request.selection = draw_text(request.text, QStringLiteral("Liberation Sans"), 40);
  request.faces = faces;
  request.max_results = 50;
  const auto outcome = patchy::ui::run_font_match(request, cancel);
  CHECK(outcome.error.isEmpty());
  CHECK(outcome.faces_skipped > 0);
  CHECK(outcome.faces_tried + outcome.faces_skipped == static_cast<int>(faces.size()));
  CHECK(!outcome.candidates.empty());
  CHECK(outcome.candidates.front().family == QStringLiteral("Liberation Sans"));
  for (const auto& candidate : outcome.candidates) {
    CHECK(candidate.family != QStringLiteral("Lobster") && candidate.family != QStringLiteral("Montserrat"));
  }
  // An empty selection or no text says why and ranks nothing.
  request.selection = QImage(60, 30, QImage::Format_RGBA8888);
  request.selection.fill(Qt::white);
  const auto blank = patchy::ui::run_font_match(request, cancel);
  CHECK(!blank.error.isEmpty() && blank.candidates.empty());
  request.selection = draw_text(QStringLiteral("abc"), QStringLiteral("Carlito"), 30);
  request.text = QStringLiteral("   ");
  const auto untyped = patchy::ui::run_font_match(request, cancel);
  CHECK(!untyped.error.isEmpty() && untyped.candidates.empty());
}

void select_document_rect(patchy::ui::CanvasWidget& canvas, QRect rect) {
  auto snapshot = canvas.capture_selection_snapshot();
  snapshot.selection = QRegion(rect);
  snapshot.display_region = snapshot.selection;
  snapshot.mask_bounds = QRect();
  snapshot.mask_alpha = QImage();
  canvas.apply_selection_snapshot(snapshot);
  QApplication::processEvents();
}

QAction* find_action(MainWindow& window) {
  auto* action = window.findChild<QAction*>(QStringLiteral("typeFindMatchingFontAction"));
  CHECK(action != nullptr);
  return action;
}

void ui_find_matching_font_needs_a_selection() {
  register_open_fonts();
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 300, 120);
  // Chosen without one, the command takes the marquee and opens once a box is drawn.
  find_action(window)->trigger();
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Drag a box around one line")));
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr && canvas->tool() == patchy::ui::CanvasTool::Marquee);
  const auto drag = [canvas](QPoint from, QPoint to) {
    const auto a = canvas->widget_position_for_document_point(from);
    const auto b = canvas->widget_position_for_document_point(to);
    patchy::test::ui::send_mouse(*canvas, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
    patchy::test::ui::send_mouse(*canvas, QEvent::MouseMove, (a + b) / 2, Qt::NoButton, Qt::LeftButton);
    patchy::test::ui::send_mouse(*canvas, QEvent::MouseMove, b, Qt::NoButton, Qt::LeftButton);
    patchy::test::ui::send_mouse(*canvas, QEvent::MouseButtonRelease, b, Qt::LeftButton, Qt::NoButton);
    patchy::test::ui::process_events_for(60);
  };
  int opened = 0;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&opened](QDialog& dialog) {
    ++opened;
    dialog.reject();
  });
  drag(QPoint(20, 20), QPoint(200, 80));
  CHECK(opened == 1);
  // Only that one box: the next selection opens nothing, and neither does one after another tool.
  const auto quiet = [&] {
    if (auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("findMatchingFontDialog"))) {
      ++opened;
      dialog->reject();
    }
  };
  QTimer::singleShot(40, &window, quiet);
  drag(QPoint(30, 30), QPoint(150, 70));
  CHECK(opened == 1);
}

// The dialog: Read Text fills the field from the (fake) recognition engine, Find Fonts ranks
// the faces, the drawn one first, and Use Font makes it the Type tool's font and size.
void ui_find_matching_font_dialog_sets_the_type_tool_font() {
  register_open_fonts();
  const patchy::test::ui::SettingsGroupRestorer settings{QStringLiteral("fontMatch")};
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 520, 160);
  patchy::test::ui::OcrTestPage page(480, 120);
  const QRect ink = page.draw(QStringLiteral("Mountain View"), 20, 20, drawing_font(QStringLiteral("Montserrat"), 48));
  const patchy::test::ui::ScopedOcrEngines engines({patchy::test::ui::ocr_fake_for(page)});
  add_ocr_scan_layer(window, page.image, QPoint(20, 20));
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  select_document_rect(*canvas, ink.translated(20, 20).adjusted(-8, -8, 8, 8));

  bool saw = false;
  QStringList listed;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    auto* text = dialog.findChild<QLineEdit*>(QStringLiteral("findMatchingFontTextEdit"));
    auto* read = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextButton"));
    auto* find = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontFindButton"));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("findMatchingFontResultList"));
    auto* use = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontUseButton"));
    auto* preview = dialog.findChild<QLabel*>(QStringLiteral("findMatchingFontSelectionPreview"));
    DRIVER_CHECK(text != nullptr && read != nullptr && find != nullptr && list != nullptr &&
                            use != nullptr && preview != nullptr);
    if (text == nullptr || read == nullptr || find == nullptr || list == nullptr || use == nullptr) {
      dialog.reject();
      return;
    }
    DRIVER_CHECK(read->isEnabled());
    DRIVER_CHECK(!use->isEnabled());
    read->click();
    DRIVER_CHECK(text->text() == QStringLiteral("Mountain View"));
    find->click();
    QElapsedTimer timer;
    timer.start();
    while (list->count() == 0 && timer.elapsed() < 60000) {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    for (int row = 0; row < list->count(); ++row) {
      listed << list->item(row)->text();
    }
    DRIVER_CHECK(list->count() > 0 && use->isEnabled());
    saw = true;
    use->click();
  });
  find_action(window)->trigger();
  CHECK(saw);
  CHECK(!listed.isEmpty());
  CHECK(listed.value(0).startsWith(QStringLiteral("Montserrat")));
  auto* family = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  CHECK(family != nullptr && family->currentFont().family() == QStringLiteral("Montserrat"));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Montserrat")));
}

// A document with a drawn line selected and `engines` as the recognition engines, then the dialog
// opened and handed to `drive`.
void drive_find_matching_font(const std::vector<std::shared_ptr<patchy::ocr::Engine>>& engines,
                              const std::function<void(QDialog&)>& drive) {
  register_open_fonts();
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 640, 240);
  patchy::test::ui::OcrTestPage page(600, 200);
  page.draw(QStringLiteral("120 fps!"), 20, 40, drawing_font(QStringLiteral("Montserrat"), 96));
  const patchy::test::ui::ScopedOcrEngines scoped(engines);
  add_ocr_scan_layer(window, page.image, QPoint(20, 20));
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  select_document_rect(*canvas, QRect(20, 20, 600, 200));
  bool saw = false;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    saw = true;
    drive(dialog);
    dialog.reject();
  });
  find_action(window)->trigger();
  CHECK(saw);
}

// Read Text fills in everything the engine read. An engine may report one row in pieces, each
// a line of its own (the model engine: "120" and "fps!" in large heavy lettering, desk card
// local-084); the field used to keep the first piece only.
void ui_find_matching_font_read_text_joins_the_pieces_of_a_row() {
  const patchy::test::ui::SettingsGroupRestorer settings{QStringLiteral("fontMatch")};
  patchy::ocr::FakeEngineConfig config;
  // In the selection's pixels, the right piece listed first: taller, its centre lower.
  config.lines = {{patchy::ocr::Box{330, 30, 240, 150}, "fps!"}, {patchy::ocr::Box{30, 50, 230, 96}, "120"}};
  const auto engine = patchy::ocr::make_fake_engine(config);
  drive_find_matching_font({engine}, [&](QDialog& dialog) {
    auto* text = dialog.findChild<QLineEdit*>(QStringLiteral("findMatchingFontTextEdit"));
    auto* read = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextButton"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("findMatchingFontStatusLabel"));
    DRIVER_CHECK(text != nullptr && read != nullptr && status != nullptr);
    if (text == nullptr || read == nullptr || status == nullptr) {
      return;
    }
    DRIVER_CHECK(read->isEnabled());
    read->click();
    DRIVER_CHECK(text->text() == QStringLiteral("120 fps!"));
    DRIVER_CHECK(status->text().contains(QStringLiteral("Check the text")));
    // A selection that holds two rows asks for one line (ui_find_matching_font_several_lines_ask_for_one).
    // A box that still holds both: all of it, on the field's one line, and the status says so.
    engine->set_lines({{patchy::ocr::Box{30, 110, 300, 60}, "second row"},
                       {patchy::ocr::Box{30, 20, 120, 60}, "first"},
                       {patchy::ocr::Box{200, 24, 100, 56}, "row"}});
    when_dialog_visible(QStringLiteral("findMatchingFontLineDialog"), [&](QDialog& picker) {
      auto* canvas = picker.findChild<QWidget*>(QStringLiteral("findMatchingFontLineCanvas"));
      auto* use_line = picker.findChild<QPushButton*>(QStringLiteral("findMatchingFontLineUseButton"));
      DRIVER_CHECK(canvas != nullptr && use_line != nullptr);
      if (canvas == nullptr || use_line == nullptr) {
        picker.reject();
        return;
      }
      const QPoint from(canvas->width() / 4, canvas->height() / 4);
      const QPoint to(canvas->width() * 3 / 4, canvas->height() * 3 / 4);
      patchy::test::ui::send_mouse(*canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
      patchy::test::ui::send_mouse(*canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
      patchy::test::ui::send_mouse(*canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      // What the engine reads in the box's own pixels (the middle half of the selection).
      engine->set_lines({{patchy::ocr::Box{10, 60, 200, 30}, "second row"},
                         {patchy::ocr::Box{10, 10, 80, 30}, "first"},
                         {patchy::ocr::Box{120, 12, 70, 28}, "row"}});
      use_line->click();
    });
    read->click();
    DRIVER_CHECK(text->text() == QStringLiteral("first row second row"));
    DRIVER_CHECK(status->text().contains(QStringLiteral("more than one line")));
    // Nothing read leaves the field as it was.
    engine->set_lines({});
    read->click();
    DRIVER_CHECK(text->text() == QStringLiteral("first row second row"));
    DRIVER_CHECK(status->text().contains(QStringLiteral("No text was recognized")));
  });
}

// A result row draws the typed line at a height that can be read: a line too long for that shows
// its first whole words (desk card local-084: a page of text gave rows a pixel or two high). Only
// the picture is cut.
void ui_font_match_row_text_keeps_whole_words() {
  const QString line = QStringLiteral("GAME PROGRAM CARTRIDGE LIMITED NINETY DAY WARRANTY");
  const auto up_to = [](int characters) {
    return [characters](const QString& part) { return part.size() <= characters; };
  };
  CHECK(patchy::ui::font_match_row_text(line, up_to(100)) == line);
  CHECK(patchy::ui::font_match_row_text(line, up_to(30)) == QStringLiteral("GAME PROGRAM CARTRIDGE LIMITED"));
  CHECK(patchy::ui::font_match_row_text(line, up_to(29)) == QStringLiteral("GAME PROGRAM CARTRIDGE"));
  CHECK(patchy::ui::font_match_row_text(line, up_to(12)) == QStringLiteral("GAME PROGRAM"));
  CHECK(patchy::ui::font_match_row_text(line, up_to(11)) == QStringLiteral("GAME"));
  // The first word always shows, and a single word is never cut inside.
  CHECK(patchy::ui::font_match_row_text(line, up_to(2)) == QStringLiteral("GAME"));
  CHECK(patchy::ui::font_match_row_text(QStringLiteral("Supercalifragilistic"), up_to(5)) ==
        QStringLiteral("Supercalifragilistic"));
  CHECK(patchy::ui::font_match_row_text(line, {}) == line);
  // Every count of words is found, whatever the length of the line.
  QStringList words;
  for (int count = 1; count <= 40; ++count) {
    words << QStringLiteral("word");
    const QString text = words.join(QLatin1Char(' '));
    for (int keep = 1; keep <= count; ++keep) {
      const QString expected = words.mid(0, keep).join(QLatin1Char(' '));
      CHECK(patchy::ui::font_match_row_text(text, up_to(static_cast<int>(expected.size()))) == expected);
    }
  }
}

// The box a drag marks on the enlarged selection: inside the picture, either direction, and a
// click is no box.
void ui_font_match_line_box_is_the_drag_inside_the_image() {
  using patchy::ui::font_match_line_box;
  const QSize image(400, 300);
  CHECK(font_match_line_box(image, QPoint(20, 30), QPoint(220, 80)) == QRect(20, 30, 200, 50));
  CHECK(font_match_line_box(image, QPoint(220, 80), QPoint(20, 30)) == QRect(20, 30, 200, 50));
  CHECK(font_match_line_box(image, QPoint(-50, -10), QPoint(900, 40)) == QRect(0, 0, 400, 40));
  CHECK(font_match_line_box(image, QPoint(100, 100), QPoint(102, 180)).isEmpty());
  CHECK(font_match_line_box(image, QPoint(100, 100), QPoint(100, 100)).isEmpty());
  CHECK(font_match_line_box(QSize(), QPoint(0, 0), QPoint(50, 50)).isEmpty());
}

// Clicks Find Fonts and waits for the rows.
void find_fonts_and_wait(QPushButton& find, QListWidget& list) {
  find.click();
  QElapsedTimer timer;
  timer.start();
  while (list.count() == 0 && timer.elapsed() < 60000) {
    QApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  // The rows arrive inside one event: let the layout settle (the Stop button is Find Fonts again)
  // before a caller saves a picture.
  QApplication::processEvents(QEventLoop::AllEvents, 20);
}

void ui_find_matching_font_long_lines_show_their_first_words() {
  const patchy::test::ui::SettingsGroupRestorer settings{QStringLiteral("fontMatch")};
  drive_find_matching_font({}, [&](QDialog& dialog) {
    auto* text = dialog.findChild<QLineEdit*>(QStringLiteral("findMatchingFontTextEdit"));
    auto* find = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontFindButton"));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("findMatchingFontResultList"));
    DRIVER_CHECK(text != nullptr && find != nullptr && list != nullptr);
    if (text == nullptr || find == nullptr || list == nullptr) {
      return;
    }
    // A short line is drawn whole.
    text->setText(QStringLiteral("120 fps!"));
    find_fonts_and_wait(*find, *list);
    DRIVER_CHECK(list->count() > 0);
    for (int row = 0; row < list->count(); ++row) {
      DRIVER_CHECK(!list->item(row)->data(patchy::ui::kFindMatchingFontCutRole).toBool());
      DRIVER_CHECK(list->item(row)->data(patchy::ui::kFindMatchingFontShownTextRole).toString() ==
                   QStringLiteral("120 fps!"));
    }
    patchy::test::ui::save_widget_artifact("ui_find_matching_font_short_line_rows", dialog);
    // A long one shows whole words from its start, in every row, and never nothing. No longer than
    // this: the comparison's time grows with the line, over every font the machine has.
    const QString page = QStringLiteral("GAME PROGRAM CARTRIDGE LIMITED NINETY DAY WARRANTY");
    text->setText(page);
    list->clear();
    find_fonts_and_wait(*find, *list);
    DRIVER_CHECK(list->count() > 0);
    for (int row = 0; row < list->count(); ++row) {
      const auto* item = list->item(row);
      const QString shown = item->data(patchy::ui::kFindMatchingFontShownTextRole).toString();
      DRIVER_CHECK(item->data(patchy::ui::kFindMatchingFontCutRole).toBool());
      DRIVER_CHECK(!shown.isEmpty() && shown.size() < page.size());
      DRIVER_CHECK(page.startsWith(shown + QLatin1Char(' ')));
      DRIVER_CHECK(!item->icon().isNull());
    }
    patchy::test::ui::save_widget_artifact("ui_find_matching_font_long_line_rows", dialog);
  });
}

// A selection of two lines, the first in Lobster and the second in Montserrat, with the dialog
// open on it; `engine` reads both until the test says otherwise.
void drive_two_line_selection(const std::function<void(QDialog&, patchy::ocr::FakeEngine&, const QRect& first,
                                                        const QRect& second, const QImage& selection)>& drive) {
  register_open_fonts();
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 640, 300);
  patchy::test::ui::OcrTestPage page(600, 260);
  const QRect first = page.draw(QStringLiteral("Grand Opening"), 20, 20, drawing_font(QStringLiteral("Lobster"), 64));
  const QRect second = page.draw(QStringLiteral("Mountain View"), 20, 140, drawing_font(QStringLiteral("Montserrat"), 64));
  const auto engine = patchy::test::ui::ocr_fake_for(page);
  const patchy::test::ui::ScopedOcrEngines scoped({engine});
  add_ocr_scan_layer(window, page.image, QPoint(20, 20));
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  select_document_rect(*canvas, QRect(20, 20, 600, 260));
  bool saw = false;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    saw = true;
    drive(dialog, *engine, first, second, page.image);
    dialog.reject();
  });
  find_action(window)->trigger();
  CHECK(saw);
}

// Drags a box around `line` (the selection's pixels) in the Pick One Line window.
void drag_line_box(QWidget& canvas, const QSize& selection, const QRect& line) {
  const double scale = std::min(static_cast<double>(canvas.width()) / selection.width(),
                                static_cast<double>(canvas.height()) / selection.height());
  const QPointF origin((canvas.width() - selection.width() * scale) / 2.0,
                       (canvas.height() - selection.height() * scale) / 2.0);
  const auto at = [&](const QPoint& point) {
    return QPoint(static_cast<int>(std::lround(origin.x() + point.x() * scale)),
                  static_cast<int>(std::lround(origin.y() + point.y() * scale)));
  };
  const QRect box = line.adjusted(-6, -6, 6, 6);
  const QPoint from = at(box.topLeft());
  const QPoint to = at(box.bottomRight());
  patchy::test::ui::send_mouse(canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
  patchy::test::ui::send_mouse(canvas, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
  patchy::test::ui::send_mouse(canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
  patchy::test::ui::send_mouse(canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

// A selection that holds several lines is not read into the field as one line any more (desk
// card local-084: a page of text). Read Text asks the user to drag a box around one line; that
// box is then what is shown, read and compared. The line is marked by hand: nothing looks for it.
void ui_find_matching_font_several_lines_ask_for_one() {
  const patchy::test::ui::SettingsGroupRestorer settings{QStringLiteral("fontMatch")};
  drive_two_line_selection([&](QDialog& dialog, patchy::ocr::FakeEngine& engine, const QRect& first,
                               const QRect& second, const QImage& page) {
    const QSize selection = page.size();
    auto* text = dialog.findChild<QLineEdit*>(QStringLiteral("findMatchingFontTextEdit"));
    auto* read = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextButton"));
    auto* find = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontFindButton"));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("findMatchingFontResultList"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("findMatchingFontStatusLabel"));
    auto* preview = dialog.findChild<QLabel*>(QStringLiteral("findMatchingFontSelectionPreview"));
    auto* pick = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontPickLineButton"));
    auto* whole = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontWholeSelectionButton"));
    DRIVER_CHECK(text != nullptr && read != nullptr && find != nullptr && list != nullptr && status != nullptr &&
                 preview != nullptr && pick != nullptr && whole != nullptr);
    if (text == nullptr || read == nullptr || find == nullptr || list == nullptr || status == nullptr ||
        preview == nullptr || pick == nullptr || whole == nullptr) {
      return;
    }
    const auto all_lines = std::vector<patchy::ocr::FakeLine>{
        {patchy::ocr::Box{static_cast<double>(first.x()), static_cast<double>(first.y()),
                          static_cast<double>(first.width()), static_cast<double>(first.height())},
         "Grand Opening", false},
        {patchy::ocr::Box{static_cast<double>(second.x()), static_cast<double>(second.y()),
                          static_cast<double>(second.width()), static_cast<double>(second.height())},
         "Mountain View", false}};
    const double whole_ratio = static_cast<double>(preview->pixmap().width()) / preview->pixmap().height();
    DRIVER_CHECK(pick->isEnabled() && !whole->isVisible());

    // Closed without a box: the field stays empty and the status says what to do.
    int asked = 0;
    when_dialog_visible(QStringLiteral("findMatchingFontLineDialog"), [&](QDialog& picker) {
      ++asked;
      auto* use_line = picker.findChild<QPushButton*>(QStringLiteral("findMatchingFontLineUseButton"));
      DRIVER_CHECK(use_line != nullptr && !use_line->isEnabled());
      picker.reject();
    });
    read->click();
    DRIVER_CHECK(asked == 1);
    DRIVER_CHECK(text->text().isEmpty());
    DRIVER_CHECK(status->text().contains(QStringLiteral("several lines")));
    DRIVER_CHECK(!whole->isVisible());

    // A box around the second line: the engine then reads that line alone, as it would in the
    // box's pixels, and the field holds it.
    when_dialog_visible(QStringLiteral("findMatchingFontLineDialog"), [&](QDialog& picker) {
      ++asked;
      auto* canvas = picker.findChild<QWidget*>(QStringLiteral("findMatchingFontLineCanvas"));
      auto* use_line = picker.findChild<QPushButton*>(QStringLiteral("findMatchingFontLineUseButton"));
      DRIVER_CHECK(canvas != nullptr && use_line != nullptr);
      if (canvas == nullptr || use_line == nullptr) {
        picker.reject();
        return;
      }
      // A click is no box.
      patchy::test::ui::send_mouse(*canvas, QEvent::MouseButtonPress, QPoint(40, 40), Qt::LeftButton, Qt::LeftButton);
      patchy::test::ui::send_mouse(*canvas, QEvent::MouseButtonRelease, QPoint(40, 40), Qt::LeftButton, Qt::NoButton);
      DRIVER_CHECK(!use_line->isEnabled());
      drag_line_box(*canvas, selection, second);
      DRIVER_CHECK(use_line->isEnabled());
      patchy::test::ui::save_widget_artifact("ui_find_matching_font_pick_one_line", picker);
      engine.set_lines({{patchy::ocr::Box{6, 6, static_cast<double>(second.width()),
                                          static_cast<double>(second.height())},
                         "Mountain View", false}});
      use_line->click();
    });
    read->click();
    DRIVER_CHECK(asked == 2);
    DRIVER_CHECK(text->text() == QStringLiteral("Mountain View"));
    DRIVER_CHECK(status->text().contains(QStringLiteral("Check the text")));
    DRIVER_CHECK(whole->isVisible());
    // The preview shows the box: a single line is far wider than the two were.
    const double line_ratio = static_cast<double>(preview->pixmap().width()) / preview->pixmap().height();
    DRIVER_CHECK(line_ratio > whole_ratio * 1.8);
    // The comparison is of the box too: the second line's font, not the first's.
    find_fonts_and_wait(*find, *list);
    DRIVER_CHECK(list->count() > 0 && list->item(0)->text().startsWith(QStringLiteral("Montserrat")));
    patchy::test::ui::save_widget_artifact("ui_find_matching_font_one_line_picked", dialog);

    // Whole Selection goes back: the results for the box are dropped with it.
    whole->click();
    DRIVER_CHECK(!whole->isVisible() && list->count() == 0);
    const double back_ratio = static_cast<double>(preview->pixmap().width()) / preview->pixmap().height();
    DRIVER_CHECK(std::abs(back_ratio - whole_ratio) < 0.05);

    // The button marks a line without any reading: the first line now, typed by hand.
    engine.set_lines(all_lines);
    when_dialog_visible(QStringLiteral("findMatchingFontLineDialog"), [&](QDialog& picker) {
      ++asked;
      auto* canvas = picker.findChild<QWidget*>(QStringLiteral("findMatchingFontLineCanvas"));
      auto* use_line = picker.findChild<QPushButton*>(QStringLiteral("findMatchingFontLineUseButton"));
      if (canvas == nullptr || use_line == nullptr) {
        picker.reject();
        return;
      }
      drag_line_box(*canvas, selection, first);
      use_line->click();
    });
    pick->click();
    DRIVER_CHECK(asked == 3);
    DRIVER_CHECK(whole->isVisible());
    DRIVER_CHECK(text->text() == QStringLiteral("Mountain View"));  // nothing was read
    DRIVER_CHECK(status->text().contains(QStringLiteral("line you marked")));
    text->setText(QStringLiteral("Grand Opening"));
    find_fonts_and_wait(*find, *list);
    // The first line's font now: what the matcher itself finds for those pixels. (A machine may
    // have a font that draws like Lobster under another name, which is then listed in its place.)
    patchy::ui::FontMatchRequest request;
    request.selection = page.copy(first.adjusted(-6, -6, 6, 6));
    request.text = QStringLiteral("Grand Opening");
    request.faces = patchy::ui::font_match_faces();
    request.max_results = 1;
    const std::atomic<bool> cancel{false};
    const auto direct = patchy::ui::run_font_match(request, cancel);
    DRIVER_CHECK(!direct.candidates.empty());
    DRIVER_CHECK(list->count() > 0 && !list->item(0)->text().startsWith(QStringLiteral("Montserrat")));
    if (!direct.candidates.empty() && list->count() > 0) {
      DRIVER_CHECK(list->item(0)->text().startsWith(direct.candidates.front().family));
    }
    DRIVER_CHECK(open_faces().size() >= static_cast<std::size_t>(kFamilies.size()));
  });
}

// Read Text Settings opens the engine and language choice every text recognition dialog shares.
// It stays on when no engine can run, which is when the user needs it, and Read Text follows
// what was chosen there.
void ui_find_matching_font_opens_the_text_recognition_settings() {
  const patchy::test::ui::SettingsGroupRestorer match_settings{QStringLiteral("fontMatch")};
  const patchy::test::ui::SettingsGroupRestorer ocr_settings{QStringLiteral("ocr")};
  // What the choice dialog showed: whether it could be accepted. It is accepted when it can be.
  const auto answer_settings = [](bool* could_accept, int* opened) {
    when_dialog_visible(QStringLiteral("findMatchingFontOcrDialog"), [could_accept, opened](QDialog& choice) {
      ++*opened;
      auto* ok = choice.findChild<QPushButton*>(QStringLiteral("findMatchingFontOcrOkButton"));
      auto* engines = choice.findChild<QComboBox*>(QStringLiteral("findMatchingFontOcrEngineCombo"));
      DRIVER_CHECK(ok != nullptr && engines != nullptr);
      *could_accept = ok != nullptr && ok->isEnabled();
      if (*could_accept) {
        ok->click();
      } else {
        choice.reject();
      }
    });
  };

  // No engine at all: Read Text is off and says why, the settings button is on.
  drive_find_matching_font({}, [&](QDialog& dialog) {
    auto* read = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextButton"));
    auto* settings = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextSettingsButton"));
    DRIVER_CHECK(read != nullptr && settings != nullptr);
    if (read == nullptr || settings == nullptr) {
      return;
    }
    DRIVER_CHECK(!read->isEnabled() && !read->toolTip().isEmpty());
    DRIVER_CHECK(settings->isEnabled() && !settings->toolTip().isEmpty());
    bool could_accept = true;
    int opened = 0;
    answer_settings(&could_accept, &opened);
    settings->click();
    DRIVER_CHECK(opened == 1 && !could_accept);
    DRIVER_CHECK(!read->isEnabled());
  });

  // Two engines, the second one stored as the pick: Read Text reads with it. The settings show
  // the same pick, and accepting them says what Read Text uses.
  patchy::ocr::FakeEngineConfig first;
  first.id = "fake";
  first.display_name = "First engine";
  first.lines = {{patchy::ocr::Box{30, 50, 230, 96}, "from the first"}};
  patchy::ocr::FakeEngineConfig second;
  second.id = "fake2";
  second.display_name = "Second engine";
  second.lines = {{patchy::ocr::Box{30, 50, 230, 96}, "from the second"}};
  {
    auto stored = patchy::ui::app_settings();
    stored.setValue(QStringLiteral("ocr/engine"), QStringLiteral("fake2"));
    stored.setValue(QStringLiteral("ocr/language"), QStringLiteral("en-US"));
  }
  drive_find_matching_font({patchy::ocr::make_fake_engine(first), patchy::ocr::make_fake_engine(second)},
                           [&](QDialog& dialog) {
    auto* text = dialog.findChild<QLineEdit*>(QStringLiteral("findMatchingFontTextEdit"));
    auto* read = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextButton"));
    auto* settings = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextSettingsButton"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("findMatchingFontStatusLabel"));
    DRIVER_CHECK(text != nullptr && read != nullptr && settings != nullptr && status != nullptr);
    if (text == nullptr || read == nullptr || settings == nullptr || status == nullptr) {
      return;
    }
    DRIVER_CHECK(read->isEnabled());
    read->click();
    DRIVER_CHECK(text->text() == QStringLiteral("from the second"));
    // Another pick stored while the dialog is open (as its settings would): the next press uses it.
    patchy::ui::app_settings().setValue(QStringLiteral("ocr/engine"), QStringLiteral("fake"));
    read->click();
    DRIVER_CHECK(text->text() == QStringLiteral("from the first"));
    bool could_accept = false;
    int opened = 0;
    answer_settings(&could_accept, &opened);
    settings->click();
    DRIVER_CHECK(opened == 1 && could_accept);
    DRIVER_CHECK(status->text().contains(QStringLiteral("Read Text uses")) &&
                 status->text().contains(QStringLiteral("First engine")));
    DRIVER_CHECK(read->isEnabled());
    DRIVER_CHECK(patchy::ui::app_settings().value(QStringLiteral("ocr/engine")).toString() == QStringLiteral("fake"));
  });
}

// Create Text Layer (desk card local-084, docs/font-matching.md "Create Text Layer"). A line in
// Montserrat, dark red on white, on a scan layer with a box selected around it.
// The line sits near the top of the page: the fake engine reports a line only when its centre, in
// page pixels, is inside the picture it is given, and that is the selection.
struct CreateTextLayerScene {
  QRect ink;                   // the drawn line's ink, document pixels
  patchy::LayerId scan{};
  std::vector<std::uint8_t> scan_bytes;
};

const QColor kSceneInk(176, 32, 44);

// Opens the dialog on the scene and hands it to `drive`, which ends it (Create Text Layer or
// reject). Returns the window state through `after`, called while the window is alive.
void drive_create_text_layer(const std::function<void(QDialog&, MainWindow&)>& drive,
                             const std::function<void(MainWindow&, const CreateTextLayerScene&)>& after) {
  register_open_fonts();
  const patchy::test::ui::SettingsGroupRestorer settings{QStringLiteral("fontMatch")};
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 560, 200);
  patchy::test::ui::OcrTestPage page(500, 140);
  CreateTextLayerScene scene;
  scene.ink = page.draw(QStringLiteral("Mountain View"), 24, 6, drawing_font(QStringLiteral("Montserrat"), 48),
                        kSceneInk)
                  .translated(30, 30);
  const patchy::test::ui::ScopedOcrEngines engines({patchy::test::ui::ocr_fake_for(page)});
  scene.scan = add_ocr_scan_layer(window, page.image, QPoint(30, 30));
  {
    const auto& document = std::as_const(MainWindowTestAccess::document(window));
    const auto* scan = document.find_layer(scene.scan);
    CHECK(scan != nullptr);
    const auto bytes = scan->pixels().data();
    scene.scan_bytes.assign(bytes.begin(), bytes.end());
  }
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  select_document_rect(*canvas, scene.ink.adjusted(-10, -8, 12, 9));
  bool saw = false;
  when_dialog_visible(QStringLiteral("findMatchingFontDialog"), [&](QDialog& dialog) {
    saw = true;
    drive(dialog, window);
    if (dialog.isVisible()) {
      dialog.reject();
    }
  });
  find_action(window)->trigger();
  CHECK(saw);
  after(window, scene);
}

struct CreateTextLayerControls {
  QLineEdit* text = nullptr;
  QPushButton* read = nullptr;
  QPushButton* find = nullptr;
  QListWidget* list = nullptr;
  QPushButton* create = nullptr;
  QLabel* note = nullptr;
  [[nodiscard]] bool all() const {
    return text != nullptr && read != nullptr && find != nullptr && list != nullptr && create != nullptr &&
           note != nullptr;
  }
};

CreateTextLayerControls create_text_layer_controls(QDialog& dialog) {
  CreateTextLayerControls controls;
  controls.text = dialog.findChild<QLineEdit*>(QStringLiteral("findMatchingFontTextEdit"));
  controls.read = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontReadTextButton"));
  controls.find = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontFindButton"));
  controls.list = dialog.findChild<QListWidget*>(QStringLiteral("findMatchingFontResultList"));
  controls.create = dialog.findChild<QPushButton*>(QStringLiteral("findMatchingFontCreateLayerButton"));
  controls.note = dialog.findChild<QLabel*>(QStringLiteral("findMatchingFontLayerNote"));
  DRIVER_CHECK(controls.all());
  return controls;
}

// The text layers of the document, top first.
std::vector<const patchy::Layer*> text_layers_of(const patchy::Document& document) {
  std::vector<const patchy::Layer*> found;
  for (auto layer = document.layers().rbegin(); layer != document.layers().rend(); ++layer) {
    if (layer->metadata().contains(patchy::kLayerMetadataText)) {
      found.push_back(&*layer);
    }
  }
  return found;
}

QRect layer_ink(const patchy::Layer& layer) {
  const auto ink = patchy::visible_alpha_local_bounds(layer);
  CHECK(ink.has_value());
  const auto bounds = layer.bounds();
  return QRect(bounds.x + ink->x, bounds.y + ink->y, ink->width, ink->height);
}

// The made line sits on the drawn one: the same face at the fitted size, so a few pixels.
void check_line_sits_on(const patchy::Layer& layer, const QRect& drawn) {
  const QRect ink = layer_ink(layer);
  if (std::abs(ink.left() - drawn.left()) > 4 || std::abs(ink.top() - drawn.top()) > 4 ||
      std::abs(ink.bottom() - drawn.bottom()) > 4 || std::abs(ink.right() - drawn.right()) > 12) {
    throw std::runtime_error(QStringLiteral("text layer ink %1,%2 %3x%4, drawn line %5,%6 %7x%8")
                                 .arg(ink.x())
                                 .arg(ink.y())
                                 .arg(ink.width())
                                 .arg(ink.height())
                                 .arg(drawn.x())
                                 .arg(drawn.y())
                                 .arg(drawn.width())
                                 .arg(drawn.height())
                                 .toStdString());
  }
}

void check_matched_text_layer(const patchy::Layer& layer, const QString& text) {
  CHECK(QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataText)) == text);
  CHECK(QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataTextFont)) == QStringLiteral("Montserrat"));
  const int size = std::atoi(layer.metadata().at(patchy::kLayerMetadataTextSize).c_str());
  CHECK(std::abs(size - 48) <= 4);
  const QColor color(QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataTextColor)));
  CHECK(color.isValid());
  CHECK(std::abs(color.red() - kSceneInk.red()) <= 16 && std::abs(color.green() - kSceneInk.green()) <= 16 &&
        std::abs(color.blue() - kSceneInk.blue()) <= 16);
  // An ordinary layer: fully opaque, Normal.
  CHECK(layer.opacity() == 1.0F);
  CHECK(layer.fill_opacity() == 1.0F);
  CHECK(layer.blend_mode() == patchy::BlendMode::Normal);
  CHECK(layer.visible());
}

void check_scan_untouched(MainWindow& window, const CreateTextLayerScene& scene) {
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  const auto* scan = document.find_layer(scene.scan);
  CHECK(scan != nullptr);
  const auto bytes = scan->pixels().data();
  CHECK(std::equal(bytes.begin(), bytes.end(), scene.scan_bytes.begin(), scene.scan_bytes.end()));
}

// Text the user typed: one new text layer with that text in the picked face, size and the
// line's colour, on the line, in one undo step. The image under it is not changed.
void ui_find_matching_font_create_text_layer_uses_typed_text() {
  std::size_t undo_before = 0;
  std::size_t layers_before = 0;
  bool clicked = false;
  drive_create_text_layer(
      [&](QDialog& dialog, MainWindow& window) {
        const auto controls = create_text_layer_controls(dialog);
        if (!controls.all()) {
          return;
        }
        // Nothing picked: no button, no note.
        DRIVER_CHECK(!controls.create->isEnabled());
        DRIVER_CHECK(controls.note->isHidden());
        controls.text->setFocus();
        controls.text->insert(QStringLiteral("Mountain View"));
        find_fonts_and_wait(*controls.find, *controls.list);
        DRIVER_CHECK(controls.list->count() > 0);
        DRIVER_CHECK(controls.list->currentRow() == 0);
        DRIVER_CHECK(controls.list->item(0) != nullptr &&
                     controls.list->item(0)->text().startsWith(QStringLiteral("Montserrat")));
        DRIVER_CHECK(controls.create->isEnabled());
        DRIVER_CHECK(!controls.note->isHidden());
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("the text you typed")));
        undo_before = MainWindowTestAccess::active_session_undo_depth(window);
        layers_before = std::as_const(MainWindowTestAccess::document(window)).layers().size();
        clicked = true;
        controls.create->click();
      },
      [&](MainWindow& window, const CreateTextLayerScene& scene) {
        CHECK(clicked);
        auto* canvas = MainWindowTestAccess::canvas(window);
        CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
        const auto& document = std::as_const(MainWindowTestAccess::document(window));
        CHECK(document.layers().size() == layers_before + 1);
        const auto texts = text_layers_of(document);
        CHECK(texts.size() == 1);
        // On top of the stack and active.
        CHECK(texts.front() == &document.layers().back());
        CHECK(document.active_layer_id() == texts.front()->id());
        check_matched_text_layer(*texts.front(), QStringLiteral("Mountain View"));
        check_line_sits_on(*texts.front(), scene.ink);
        check_scan_untouched(window, scene);
        CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Text layer made in Montserrat")));
        // The Type tool has the face too, as Use Font leaves it.
        auto* family = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
        CHECK(family != nullptr && family->currentFont().family() == QStringLiteral("Montserrat"));
        // One undo step, and it takes the layer away again.
        CHECK(MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
        MainWindowTestAccess::undo(window);
        CHECK(document.layers().size() == layers_before);
        CHECK(text_layers_of(document).empty());
        check_scan_untouched(window, scene);
      });
}

// Text that Read Text filled in, also after the user edited it: the layer starts empty with the
// caret in it, and the read text is in no layer. What the user then types lands on the line.
void ui_find_matching_font_create_text_layer_never_places_read_text() {
  bool clicked = false;
  drive_create_text_layer(
      [&](QDialog& dialog, MainWindow&) {
        const auto controls = create_text_layer_controls(dialog);
        if (!controls.all()) {
          return;
        }
        controls.read->click();
        DRIVER_CHECK(controls.text->text() == QStringLiteral("Mountain View"));
        find_fonts_and_wait(*controls.find, *controls.list);
        DRIVER_CHECK(controls.list->count() > 0 && controls.create->isEnabled());
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("so its text is never put into a layer")));
        DRIVER_CHECK(controls.read->toolTip().contains(QStringLiteral("never put into a layer")));
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("due to existing patents")));
        // Edited by hand, it is still the text that was read.
        controls.text->setFocus();
        controls.text->end(false);
        controls.text->backspace();
        controls.text->insert(QStringLiteral("w"));
        DRIVER_CHECK(controls.text->text() == QStringLiteral("Mountain View"));
        controls.text->setCursorPosition(0);
        controls.text->del();
        controls.text->insert(QStringLiteral("M"));
        DRIVER_CHECK(controls.text->text() == QStringLiteral("Mountain View"));
        find_fonts_and_wait(*controls.find, *controls.list);
        DRIVER_CHECK(controls.list->count() > 0 && controls.create->isEnabled());
        DRIVER_CHECK(controls.list->item(0) != nullptr &&
                     controls.list->item(0)->text().startsWith(QStringLiteral("Montserrat")));
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("starts an empty text layer")));
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("so its text is never put into a layer")));
        clicked = true;
        controls.create->click();
      },
      [&](MainWindow& window, const CreateTextLayerScene& scene) {
        CHECK(clicked);
        auto* canvas = MainWindowTestAccess::canvas(window);
        auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
        CHECK(editor != nullptr);
        // Open and empty, the caret in it; nothing in the document holds the read text.
        CHECK(editor->toPlainText().isEmpty());
        // The widget its window gives the keys to (no window is active in an offscreen run).
        CHECK(editor->window() != nullptr && editor->window()->focusWidget() == editor);
        const auto& document = std::as_const(MainWindowTestAccess::document(window));
        for (const auto* layer : text_layers_of(document)) {
          CHECK(layer->metadata().at(patchy::kLayerMetadataText).find("Mountain") == std::string::npos);
          CHECK(layer->name().find("Mountain") == std::string::npos);
        }
        CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Type the line")));
        CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("so its text is not put into a layer")));
        check_scan_untouched(window, scene);
        // The user types the line and commits: it is the layer's text, on the drawn line.
        for (const QChar letter : QStringLiteral("Mountain View")) {
          QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(letter));
          QApplication::sendEvent(editor, &press);
        }
        CHECK(editor->toPlainText() == QStringLiteral("Mountain View"));
        patchy::test::ui::send_key(*editor, Qt::Key_Return, Qt::ControlModifier);
        patchy::test::ui::process_events_for(60);
        CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
        const auto texts = text_layers_of(document);
        CHECK(texts.size() == 1);
        check_matched_text_layer(*texts.front(), QStringLiteral("Mountain View"));
        check_line_sits_on(*texts.front(), scene.ink);
        check_scan_untouched(window, scene);
      });
}

// Only a field the user emptied holds the user's own typing again: then the layer is filled in.
// The field's Undo cannot bring the read text back as typed text.
void ui_find_matching_font_create_text_layer_takes_a_cleared_field_as_typed() {
  bool clicked = false;
  drive_create_text_layer(
      [&](QDialog& dialog, MainWindow&) {
        const auto controls = create_text_layer_controls(dialog);
        if (!controls.all()) {
          return;
        }
        controls.read->click();
        DRIVER_CHECK(controls.text->text() == QStringLiteral("Mountain View"));
        controls.text->setFocus();
        controls.text->selectAll();
        controls.text->del();
        DRIVER_CHECK(controls.text->text().isEmpty());
        DRIVER_CHECK(!controls.text->isUndoAvailable());
        controls.text->undo();
        DRIVER_CHECK(controls.text->text().isEmpty());
        controls.text->insert(QStringLiteral("Mountain View"));
        find_fonts_and_wait(*controls.find, *controls.list);
        DRIVER_CHECK(controls.list->count() > 0 && controls.create->isEnabled());
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("the text you typed")));
        // Read again, it is read text again.
        controls.read->click();
        find_fonts_and_wait(*controls.find, *controls.list);
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("so its text is never put into a layer")));
        controls.text->selectAll();
        controls.text->del();
        controls.text->insert(QStringLiteral("Mountain View"));
        find_fonts_and_wait(*controls.find, *controls.list);
        DRIVER_CHECK(controls.list->count() > 0 && controls.create->isEnabled());
        DRIVER_CHECK(controls.note->text().contains(QStringLiteral("the text you typed")));
        clicked = true;
        controls.create->click();
      },
      [&](MainWindow& window, const CreateTextLayerScene& scene) {
        CHECK(clicked);
        auto* canvas = MainWindowTestAccess::canvas(window);
        CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
        const auto texts = text_layers_of(std::as_const(MainWindowTestAccess::document(window)));
        CHECK(texts.size() == 1);
        check_matched_text_layer(*texts.front(), QStringLiteral("Mountain View"));
        check_line_sits_on(*texts.front(), scene.ink);
        check_scan_untouched(window, scene);
      });
}

// Only ever in the picked font: a line is not drawn in a family Patchy does not list, and the
// window makes or starts no layer, no undo step and no change for such a pick (a download that
// never arrived), with typed text or with none. In a listed family the line has exactly the asked
// face and size.
void ui_find_matching_font_create_text_layer_needs_the_picked_font() {
  register_open_fonts();
  const QString missing = QStringLiteral("PatchyDefinitelyMissingFontForLayer");
  CHECK(!patchy::ui::font_match_family_available(missing));
  CHECK(!patchy::ui::font_match_family_available(QString()));
  CHECK(patchy::ui::font_match_family_available(QStringLiteral("Montserrat")));
  patchy::ui::FontMatchTextFace face;
  face.family = missing;
  face.pixel_size = 48;
  CHECK(!patchy::ui::draw_font_match_text_line(QStringLiteral("Mountain View"), face).has_value());
  face.family = QStringLiteral("Montserrat");
  const auto line = patchy::ui::draw_font_match_text_line(QStringLiteral("Mountain View"), face);
  CHECK(line.has_value());
  CHECK(line->settings.family == QStringLiteral("Montserrat") && line->settings.size == 48);
  CHECK(patchy::ui::font_match_missing_family_message(missing).contains(missing));

  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 400, 200);
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  auto* canvas = MainWindowTestAccess::canvas(window);
  const auto layers_before = document.layers().size();
  const auto undo_before = MainWindowTestAccess::active_session_undo_depth(window);
  patchy::ui::FindMatchingFontChoice picked;
  picked.family = missing;
  picked.pixel_size = 48;
  patchy::ui::FindMatchingFontLayer request;
  request.origin = QPoint(20, 80);
  request.color = kSceneInk;
  for (const QString& typed : {QStringLiteral("Mountain View"), QString()}) {
    request.text = typed;
    picked.layer = request;
    MainWindowTestAccess::create_matched_font_text_layer(window, QPoint(0, 0), picked);
    CHECK(document.layers().size() == layers_before);
    CHECK(text_layers_of(document).empty());
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == undo_before);
    CHECK(window.statusBar()->currentMessage().contains(missing));
  }
  // Typed text in a listed family makes the layer.
  request.text = QStringLiteral("Mountain View");
  picked.layer = request;
  picked.family = QStringLiteral("Montserrat");
  MainWindowTestAccess::create_matched_font_text_layer(window, QPoint(0, 0), picked);
  const auto texts = text_layers_of(document);
  CHECK(texts.size() == 1 && document.layers().size() == layers_before + 1);
  CHECK(QString::fromStdString(texts.front()->metadata().at(patchy::kLayerMetadataTextFont)) ==
        QStringLiteral("Montserrat"));
  CHECK(std::atoi(texts.front()->metadata().at(patchy::kLayerMetadataTextSize).c_str()) == 48);
  CHECK(texts.front()->opacity() == 1.0F && texts.front()->fill_opacity() == 1.0F);
}

// doc.findMatchingFonts over a drawn line: the drawn family first, its fitted size, and the
// options checked strictly.
void ui_script_find_matching_fonts_ranks_the_drawn_font_first() {
  register_open_fonts();
  MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 600, 200);
  patchy::test::ui::OcrTestPage page(560, 160);
  const QRect ink = page.draw(QStringLiteral("Fresh Bakery"), 20, 30, drawing_font(QStringLiteral("Lobster"), 60));
  add_ocr_scan_layer(window, page.image, QPoint(20, 20));
  const QRect line = ink.translated(20, 20).adjusted(-6, -6, 6, 6);
  const QString families = QStringLiteral("['") + kFamilies.join(QStringLiteral("','")) + QStringLiteral("']");
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var rect = {x: %1, y: %2, width: %3, height: %4};
    var found = doc.findMatchingFonts('Fresh Bakery', {rect: rect, count: 3, families: %5});
    console.log('best=' + found.matches[0].family + '|' + found.matches[0].style);
    console.log('count=' + found.matches.length);
    console.log('px=' + (Math.abs(found.matches[0].pixelSize - 60) <= 4));
    console.log('ordered=' + (found.matches[0].difference <= found.matches[1].difference));
    console.log('tried=' + (found.fontsTried >= 10));
    var layerFound = doc.activeLayer.findMatchingFonts('Fresh Bakery', {rect: rect, count: 1, families: %5});
    console.log('layer=' + layerFound.matches[0].family);
    try { doc.findMatchingFonts('Fresh Bakery', {rect: rect, colour: 1}); } catch (e) { console.log('strict=' + e.message); }
    try { doc.findMatchingFonts('', {rect: rect}); } catch (e) { console.log('empty=thrown'); }
  )JS")
                                     .arg(line.x())
                                     .arg(line.y())
                                     .arg(line.width())
                                     .arg(line.height())
                                     .arg(families)));
  CHECK(backlog_contains(window, QStringLiteral("best=Lobster|Regular")));
  CHECK(backlog_contains(window, QStringLiteral("count=3")));
  CHECK(backlog_contains(window, QStringLiteral("px=true")));
  CHECK(backlog_contains(window, QStringLiteral("ordered=true")));
  CHECK(backlog_contains(window, QStringLiteral("tried=true")));
  CHECK(backlog_contains(window, QStringLiteral("layer=Lobster")));
  CHECK(backlog_contains(window, QStringLiteral("strict=Invalid findMatchingFonts option")));
  CHECK(backlog_contains(window, QStringLiteral("empty=thrown")));
}

}  // namespace

std::vector<patchy::test::TestCase> font_match_ui_tests() {
  return {
      {"ui_font_match_ranks_the_drawn_font_first_at_several_sizes", ui_font_match_ranks_the_drawn_font_first_at_several_sizes},
      {"ui_font_match_skips_fonts_missing_a_character", ui_font_match_skips_fonts_missing_a_character},
      {"ui_find_matching_font_needs_a_selection", ui_find_matching_font_needs_a_selection},
      {"ui_find_matching_font_dialog_sets_the_type_tool_font", ui_find_matching_font_dialog_sets_the_type_tool_font},
      {"ui_find_matching_font_read_text_joins_the_pieces_of_a_row", ui_find_matching_font_read_text_joins_the_pieces_of_a_row},
      {"ui_find_matching_font_opens_the_text_recognition_settings", ui_find_matching_font_opens_the_text_recognition_settings},
      {"ui_font_match_row_text_keeps_whole_words", ui_font_match_row_text_keeps_whole_words},
      {"ui_font_match_line_box_is_the_drag_inside_the_image", ui_font_match_line_box_is_the_drag_inside_the_image},
      {"ui_find_matching_font_long_lines_show_their_first_words", ui_find_matching_font_long_lines_show_their_first_words},
      {"ui_find_matching_font_several_lines_ask_for_one", ui_find_matching_font_several_lines_ask_for_one},
      {"ui_find_matching_font_create_text_layer_uses_typed_text", ui_find_matching_font_create_text_layer_uses_typed_text},
      {"ui_find_matching_font_create_text_layer_never_places_read_text",
       ui_find_matching_font_create_text_layer_never_places_read_text},
      {"ui_find_matching_font_create_text_layer_takes_a_cleared_field_as_typed",
       ui_find_matching_font_create_text_layer_takes_a_cleared_field_as_typed},
      {"ui_find_matching_font_create_text_layer_needs_the_picked_font",
       ui_find_matching_font_create_text_layer_needs_the_picked_font},
      {"ui_script_find_matching_fonts_ranks_the_drawn_font_first", ui_script_find_matching_fonts_ranks_the_drawn_font_first},
  };
}
