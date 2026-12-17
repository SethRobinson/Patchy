// Find Matching Font (GitHub issue 844, docs/font-matching.md): the installed fonts ranked by how
// closely each draws the typed text like the selected line. The faces come from the open fonts
// in third_party/fonts-web, registered here, so the ranking does not depend on the machine.

#include "ocr/ocr_fake_engine.hpp"
#include "ocr_page_fixture.hpp"
#include "ocr_test_support.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/font_matcher.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRegion>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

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
      {"ui_script_find_matching_fonts_ranks_the_drawn_font_first", ui_script_find_matching_fonts_ranks_the_drawn_font_first},
  };
}
