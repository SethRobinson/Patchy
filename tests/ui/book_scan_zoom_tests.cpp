// Scan a Book to PDF, zoom and pan in the box editor (docs/book-scan-zoom.md): the wheel
// zooms at the pointer, the middle and the right button move the view, the zoom row under
// the scan, the scan's own pixels once the zoom asks for them, and the left button, Space
// and the Fit resets as they were. Driven offscreen through the test scanner
// (PATCHY_FAKE_BOOK_SCANNER) with synthetic pages only.
#include "core/book_scan.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "ui/dialog_utils.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFont>
#include <QImage>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QTest>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using patchy::test::ui::process_events_for;
using patchy::test::ui::process_events_until;
using patchy::test::ui::send_mouse;
using patchy::test::ui::send_scroll;
using patchy::test::ui::send_wheel;

namespace {

constexpr int kDpi = 300;
// The glass of these tests: 8 x 10 inches at 300 dpi, so a scan is 2400 x 3000 pixels and
// the editor's screen-sized copy (1600 pixels long) holds about half of that.
constexpr int kBedW = 2400;
constexpr int kBedH = 3000;
// A block of lines one scan pixel wide in the middle of the page: gray in any reduced copy,
// black and white only where the scan's own pixels are shown.
constexpr QRect kFineBlock(1000, 1300, 400, 400);

struct EnvGuard {
  EnvGuard(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
  ~EnvGuard() { qunsetenv(name_); }
  EnvGuard(const EnvGuard&) = delete;
  EnvGuard& operator=(const EnvGuard&) = delete;

private:
  const char* name_;
};

QString fresh_folder(const QString& name) {
  patchy::test::ui::ensure_artifact_dir();
  const QString folder = QDir::current().filePath(QStringLiteral("test-artifacts/") + name);
  if (QDir(folder).exists()) {
    patchy::test::ui::remove_test_scratch_dir(folder);
  }
  QDir().mkpath(folder);
  return folder;
}

void wait_for_scan(patchy::ui::BookScanDialog& dialog) {
  CHECK(process_events_until([&dialog] { return !dialog.scan_in_progress(); }, 15000));
}

// A page of 6 x 8 inches in the middle of the glass, with a colored band across its top,
// small print and the block of fine lines: upright lines (`upright_lines`) or lines lying flat.
QString write_page_scan(const QString& folder, const QString& name, bool upright_lines, int hue) {
  QImage image(kBedW, kBedH, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  const QRect page(300, 300, 1800, 2400);
  const QColor band = QColor::fromHsv(hue, 220, 215);
  for (int y = page.top(); y <= page.bottom(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = page.left(); x <= page.right(); ++x) {
      QColor color(238, 238, 238);
      const int px = x - page.left();
      const int py = y - page.top();
      if (kFineBlock.contains(x, y)) {
        const bool dark = (upright_lines ? x : y) % 2 == 0;
        color = dark ? QColor(0, 0, 0) : QColor(255, 255, 255);
      } else if (px > 200 && px < 1600 && py > 150 && py < 330) {
        color = band;
      } else if (px > 250 && px < 1550 && py > 450 && py < 620 && py % 40 < 10) {
        color = QColor(45, 45, 45);
      }
      row[x * 3] = static_cast<uchar>(color.red());
      row[x * 3 + 1] = static_cast<uchar>(color.green());
      row[x * 3 + 2] = static_cast<uchar>(color.blue());
    }
  }
  // Small print above and below the block: legible only where the scan's own pixels are shown.
  QPainter painter(&image);
  QFont font(QStringLiteral("Arial"));
  font.setPixelSize(30);
  painter.setFont(font);
  painter.setPen(QColor(30, 30, 30));
  for (int line = 0; line < 7; ++line) {
    painter.drawText(QPoint(930, 990 + line * 44), QStringLiteral("Line %1: small print, sharp at 100%.").arg(line + 1));
  }
  for (int line = 0; line < 16; ++line) {
    painter.drawText(QPoint(930, 1770 + line * 44), QStringLiteral("Line %1: small print, sharp at 100%.").arg(line + 8));
  }
  painter.end();
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// The outside of an open book on the glass, for the cover step.
QString write_cover_scan(const QString& folder, const QString& name) {
  QImage image(kBedW, kBedH, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  for (int y = 900; y < 2100; ++y) {
    auto* row = image.scanLine(y);
    for (int x = 300; x < 2100; ++x) {
      row[x * 3] = 40;
      row[x * 3 + 1] = 70;
      row[x * 3 + 2] = 150;
    }
  }
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// A new book without a cover scan, one page per scan, at the scanning step.
bool start_coverless_book(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Zoom"));
  dialog.skip_cover();
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(0);
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(1);
  }
  dialog.start_page_scanning();
  QApplication::processEvents();
  return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning;
}

bool scan_next(patchy::ui::BookScanDialog& dialog, std::size_t expected) {
  dialog.start_page_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(dialog.last_error().isEmpty() && dialog.project().scans.size() == expected);
  return dialog.project().scans.size() == expected;
}

bool close_to(double a, double b, double tolerance) {
  return std::abs(a - b) <= tolerance;
}

// How the editor shows the scan: where its top left corner is drawn and widget pixels per
// scan pixel.
double view_scale(const QWidget& editor) {
  return editor.property("bookScanViewScale").toDouble();
}
QPointF view_origin(const QWidget& editor) {
  return editor.property("bookScanViewOrigin").toPointF();
}
QPointF widget_point(const QWidget& editor, QPointF scan_point) {
  return view_origin(editor) + scan_point * view_scale(editor);
}
QPointF scan_point(const QWidget& editor, QPointF widget) {
  return (widget - view_origin(editor)) / view_scale(editor);
}
// Screen pixels per scan pixel: what the zoom row calls the zoom.
double screen_zoom(const QWidget& editor) {
  return view_scale(editor) * editor.devicePixelRatioF();
}
double fit_scale(const QWidget& editor, const QSize& scan_size) {
  return std::min(editor.width() / static_cast<double>(scan_size.width()),
                  editor.height() / static_cast<double>(scan_size.height()));
}
QString detail_state(const QWidget& editor) {
  return editor.property("bookScanDetailState").toString();
}
int stale_loads(const QWidget& editor) {
  return editor.property("bookScanDetailStaleLoads").toInt();
}
bool wait_for_detail(QWidget& editor) {
  return process_events_until([&editor] { return detail_state(editor) == QLatin1String("ready"); }, 20000);
}

// What a square around the editor's middle shows: the share of pixels that are black or
// white, and how often neighbours differ along a row and down a column.
struct Lines {
  double extreme{0.0};
  double across{0.0};  // changes from one pixel to the next along a row
  double down{0.0};    // and down a column
};
Lines read_lines(QWidget& editor) {
  const QImage image = editor.grab().toImage().convertToFormat(QImage::Format_RGB32);
  const double ratio = image.width() / static_cast<double>(std::max(1, editor.width()));
  const int half = static_cast<int>(30 * ratio);
  const QPoint center(image.width() / 2, image.height() / 2);
  int total = 0;
  int extreme = 0;
  int across = 0;
  int down = 0;
  for (int y = center.y() - half; y < center.y() + half; ++y) {
    for (int x = center.x() - half; x < center.x() + half; ++x) {
      const int gray = qGray(image.pixel(x, y));
      ++total;
      extreme += gray < 60 || gray > 195 ? 1 : 0;
      across += (gray > 127) != (qGray(image.pixel(x - 1, y)) > 127) ? 1 : 0;
      down += (gray > 127) != (qGray(image.pixel(x, y - 1)) > 127) ? 1 : 0;
    }
  }
  Lines lines;
  if (total > 0) {
    lines.extreme = static_cast<double>(extreme) / total;
    lines.across = static_cast<double>(across) / total;
    lines.down = static_cast<double>(down) / total;
  }
  return lines;
}

// The editor and its zoom row.
struct View {
  QWidget* editor{nullptr};
  QPushButton* zoom_out{nullptr};
  QPushButton* zoom_in{nullptr};
  QPushButton* zoom_100{nullptr};
  QPushButton* fit{nullptr};
  QLabel* amount{nullptr};

  View(patchy::ui::BookScanDialog& dialog, const QString& prefix) {
    editor = dialog.findChild<QWidget*>(prefix + QStringLiteral("Preview"));
    zoom_out = dialog.findChild<QPushButton*>(prefix + QStringLiteral("ZoomOut"));
    zoom_in = dialog.findChild<QPushButton*>(prefix + QStringLiteral("ZoomIn"));
    zoom_100 = dialog.findChild<QPushButton*>(prefix + QStringLiteral("Zoom100"));
    fit = dialog.findChild<QPushButton*>(prefix + QStringLiteral("ZoomFit"));
    amount = dialog.findChild<QLabel*>(prefix + QStringLiteral("ZoomLabel"));
  }

  [[nodiscard]] bool found() const {
    return editor != nullptr && zoom_out != nullptr && zoom_in != nullptr && zoom_100 != nullptr && fit != nullptr &&
           amount != nullptr;
  }
  // The row shows what the editor shows.
  [[nodiscard]] bool row_matches() const {
    return amount->text() == QStringLiteral("%1%").arg(static_cast<int>(std::lround(screen_zoom(*editor) * 100.0)));
  }
};

void press(QWidget& widget, QPoint at, Qt::MouseButton button, Qt::MouseButtons held) {
  send_mouse(widget, QEvent::MouseButtonPress, at, button, held);
}
void move(QWidget& widget, QPoint at, Qt::MouseButtons held) {
  send_mouse(widget, QEvent::MouseMove, at, Qt::NoButton, held);
}
void release(QWidget& widget, QPoint at, Qt::MouseButton button, Qt::MouseButtons held) {
  send_mouse(widget, QEvent::MouseButtonRelease, at, button, held);
}

// A drag with one button: press, two moves, release.
void drag(QWidget& widget, QPoint from, QPoint by, Qt::MouseButton button) {
  press(widget, from, button, button);
  move(widget, from + by / 2, button);
  move(widget, from + by, button);
  release(widget, from + by, button, Qt::NoButton);
  QApplication::processEvents();
}

// The wheel zooms at the pointer and the middle and the right button move the view, in the
// scanning step and in the cover step; the zoom row drives the same view; the left button
// still edits the boxes and Space still scans; another scan, a new scan, a rescan and a
// changed turn return to Fit, while a box edit, Tilt and a resize keep the zoom.
void ui_book_scan_view_zooms_and_pans() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_zoom_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_zoom_project")) + QStringLiteral("/book");
  QStringList files;
  files << write_page_scan(inputs, QStringLiteral("page-1.png"), true, 20)
        << write_page_scan(inputs, QStringLiteral("page-2.png"), false, 200)
        << write_page_scan(inputs, QStringLiteral("page-3.png"), true, 120)
        << write_page_scan(inputs, QStringLiteral("page-4.png"), false, 300);
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "8x10");
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_coverless_book(dialog, project) || !scan_next(dialog, 1) || !scan_next(dialog, 2)) {
    CHECK(false);
    return;
  }
  const auto& book = dialog.project();
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact("ui_book_scan_zoom_fit", dialog);
  const View view(dialog, QStringLiteral("bookScanSpread"));
  auto* scan = dialog.findChild<QPushButton*>(QStringLiteral("bookScanScanButton"));
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* turn_right = dialog.findChild<QPushButton*>(QStringLiteral("bookScanTurnRightButton"));
  CHECK(view.found() && scan != nullptr && tilt != nullptr && turn_right != nullptr);
  if (!view.found() || scan == nullptr || tilt == nullptr || turn_right == nullptr) {
    return;
  }
  QWidget& editor = *view.editor;
  const QSize scan_size(kBedW, kBedH);
  // The scan point in the middle of the editor: it stays there through a resize.
  const auto shown_middle = [&editor] {
    return scan_point(editor, QPointF(editor.width() / 2.0, editor.height() / 2.0));
  };
  const auto same_middle = [](QPointF a, QPointF b) { return close_to(a.x(), b.x(), 1e-6) && close_to(a.y(), b.y(), 1e-6); };
  // From Fit, 100% keeps the middle of the scan in the middle of the editor.
  const auto center_at_100 = [&view] {
    view.fit->click();
    view.zoom_100->click();
  };
  const auto at_fit = [&] {
    return view.fit->isChecked() && close_to(view_scale(editor), fit_scale(editor, scan_size), 1e-9);
  };

  // A new scan is fitted, the row says so, and nothing of the full scan is read for it.
  QApplication::processEvents();
  CHECK(at_fit() && view.row_matches());
  CHECK(detail_state(editor) == QStringLiteral("none"));
  // The view and its buttons never take the focus or the default: with the focus on Scan,
  // a click on each of them leaves both there, so Space and Enter stay Scan's.
  dialog.activateWindow();
  scan->setFocus();
  QApplication::processEvents();
  CHECK(editor.focusPolicy() == Qt::NoFocus && dialog.focusWidget() == scan && scan->isDefault());
  for (QPushButton* button : {view.zoom_in, view.zoom_out, view.zoom_100, view.fit}) {
    CHECK(button->focusPolicy() == Qt::NoFocus && !button->autoDefault() && !button->isDefault());
    CHECK(button->toolTip().size() >= 30 && button->toolTip().endsWith(QLatin1Char('.')));
    // 100% is pressed further down, where the scan is read for it.
    if (button != view.zoom_100) {
      QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, button->rect().center());
      CHECK(dialog.focusWidget() == scan && scan->isDefault() && !button->isDefault());
    }
  }
  QTest::mouseClick(&editor, Qt::MiddleButton, Qt::NoModifier, editor.rect().center());
  QTest::mouseClick(&editor, Qt::RightButton, Qt::NoModifier, editor.rect().center());
  CHECK(dialog.focusWidget() == scan && scan->isDefault());
  CHECK(at_fit() && detail_state(editor) == QStringLiteral("none"));
  CHECK(view.zoom_in->toolTip().contains(QStringLiteral("mouse wheel")) &&
        view.zoom_100->toolTip().contains(QStringLiteral("middle or right mouse button")));
  CHECK(editor.toolTip().contains(QStringLiteral("mouse wheel zooms at the pointer")) &&
        editor.toolTip().contains(QStringLiteral("middle or right mouse button")));

  // The wheel zooms in from Fit, a step of the zoom ladder for each notch, and out again;
  // half a notch is not a step yet. (Just past Fit the scan still has to fill the view, so
  // the pointer's place is checked at 100%, below.)
  {
    const QPoint pointer = widget_point(editor, QPointF(700.0, 900.0)).toPoint();
    const double before = view_scale(editor);
    send_wheel(editor, pointer, 120);
    // The first step from Fit is as large as the next rung of the ladder is far away.
    CHECK(view_scale(editor) > before * 1.001 && !view.fit->isChecked() && view.row_matches());
    const double once = view_scale(editor);
    send_wheel(editor, pointer, 120);
    CHECK(view_scale(editor) > once * 1.05);
    send_wheel(editor, pointer, -120);
    CHECK(close_to(view_scale(editor), once, 1e-9));
    send_wheel(editor, pointer, -60);
    CHECK(close_to(view_scale(editor), once, 1e-9));
    send_wheel(editor, pointer, -60);
    CHECK(view_scale(editor) < once * 0.95);
    CHECK(dialog.focusWidget() != &editor);
  }

  // Fit, then 100%: one scan pixel per screen pixel, the middle of the scan kept in the middle.
  view.fit->click();
  CHECK(at_fit());
  QTest::mouseClick(view.zoom_100, Qt::LeftButton, Qt::NoModifier, view.zoom_100->rect().center());
  CHECK(dialog.focusWidget() == scan && scan->isDefault());
  CHECK(close_to(screen_zoom(editor), 1.0, 1e-9) && !view.fit->isChecked() && view.amount->text() == QStringLiteral("100%"));
  {
    const QPointF middle = scan_point(editor, QPointF(editor.width() / 2.0, editor.height() / 2.0));
    CHECK(close_to(middle.x(), kBedW / 2.0, 2.0) && close_to(middle.y(), kBedH / 2.0, 2.0));
  }
  // The scan's own pixels are being read; until they are there the copy is shown, in which
  // lines one pixel wide are gray.
  CHECK(detail_state(editor) == QStringLiteral("loading"));
  {
    const Lines copy = read_lines(editor);
    CHECK(copy.extreme < 0.2);
  }
  CHECK(wait_for_detail(editor));
  CHECK(close_to(editor.property("bookScanDetailScale").toDouble(), 1.0, 1e-12));
  {
    // Scan 2 holds lines lying flat: every pixel black or white, changing down a column
    // and never along a row.
    const Lines own = read_lines(editor);
    CHECK(own.extreme > 0.97 && own.down > 0.9 && own.across < 0.02);
    // A picture of the small print under the block, as the scan holds it.
    drag(editor, QPoint(editor.width() / 2, editor.height() / 2), QPoint(0, -editor.height() / 2 - 40), Qt::RightButton);
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("ui_book_scan_zoom_full_detail", dialog);
    center_at_100();
    CHECK(detail_state(editor) == QStringLiteral("ready"));
  }
  // A repaint draws what is in view, not the scan: far in, it reads from the scan's own
  // pixels only the widget's size at that zoom, with a pixel or two around it.
  {
    for (int i = 0; i < 8; ++i) {
      view.zoom_in->click();
    }
    CHECK(close_to(screen_zoom(editor), 16.0, 1e-9));
    const QImage far_in = editor.grab().toImage();
    CHECK(!far_in.isNull());
    const double drawn_scale = editor.property("bookScanDrawnScale").toDouble();
    CHECK(close_to(drawn_scale, 1.0, 1e-12));
    const QRect drawn = editor.property("bookScanDrawnSource").toRect();
    // Scan pixels per widget pixel: the scan fills the widget at this zoom.
    const double per_widget = drawn_scale / view_scale(editor);
    const double in_view_w = editor.width() * per_widget;
    const double in_view_h = editor.height() * per_widget;
    CHECK(drawn.width() >= in_view_w && drawn.width() <= in_view_w + 4.0);
    CHECK(drawn.height() >= in_view_h && drawn.height() <= in_view_h + 4.0);
    CHECK(QRect(0, 0, kBedW, kBedH).contains(drawn) &&
          static_cast<qint64>(drawn.width()) * drawn.height() * 100 < static_cast<qint64>(kBedW) * kBedH);
    view.zoom_100->click();
    CHECK(close_to(screen_zoom(editor), 1.0, 1e-9) && detail_state(editor) == QStringLiteral("ready"));
  }

  const QPoint center(editor.width() / 2, editor.height() / 2);
  // The wheel zooms at the pointer: the scan point under it stays under it, in and out.
  {
    const QPoint pointer(editor.width() / 3, editor.height() / 3);
    const QPointF under = scan_point(editor, QPointF(pointer));
    send_wheel(editor, pointer, 120);
    CHECK(close_to(screen_zoom(editor), 1.5, 1e-9) && view.row_matches());
    const QPointF in = widget_point(editor, under);
    CHECK(close_to(in.x(), pointer.x(), 1e-6) && close_to(in.y(), pointer.y(), 1e-6));
    send_wheel(editor, pointer, -120);
    CHECK(close_to(screen_zoom(editor), 1.0, 1e-9));
    const QPointF out = widget_point(editor, under);
    CHECK(close_to(out.x(), pointer.x(), 1e-6) && close_to(out.y(), pointer.y(), 1e-6));
    center_at_100();
  }
  // The middle button moves the view by what the pointer moves, and so does the right one.
  {
    const QPointF origin = view_origin(editor);
    drag(editor, center, QPoint(-60, -40), Qt::MiddleButton);
    CHECK(close_to(view_origin(editor).x(), origin.x() - 60.0, 1e-6) &&
          close_to(view_origin(editor).y(), origin.y() - 40.0, 1e-6));
    drag(editor, center, QPoint(90, 70), Qt::RightButton);
    CHECK(close_to(view_origin(editor).x(), origin.x() + 30.0, 1e-6) &&
          close_to(view_origin(editor).y(), origin.y() + 30.0, 1e-6));
    CHECK(close_to(screen_zoom(editor), 1.0, 1e-9) && !book.scans[1].user_edited);
    // The scan cannot be dragged out of the view.
    drag(editor, center, QPoint(9000, 9000), Qt::RightButton);
    CHECK(view_origin(editor).x() <= 0.5 && view_origin(editor).y() <= 0.5);
    drag(editor, center, QPoint(-20000, -20000), Qt::MiddleButton);
    CHECK(view_origin(editor).x() + kBedW * view_scale(editor) >= editor.width() - 0.5 &&
          view_origin(editor).y() + kBedH * view_scale(editor) >= editor.height() - 0.5);
  }
  // A trackpad's two-finger scroll moves the view too, and with Ctrl it zooms.
  {
    center_at_100();
    const QPointF origin = view_origin(editor);
    send_scroll(editor, center, QPoint(-12, -20), Qt::ScrollBegin);
    send_scroll(editor, center, QPoint(-12, -20));
    CHECK(close_to(view_origin(editor).x(), origin.x() - 24.0, 1e-6) &&
          close_to(view_origin(editor).y(), origin.y() - 40.0, 1e-6));
    CHECK(close_to(screen_zoom(editor), 1.0, 1e-9));
    send_scroll(editor, center, QPoint(0, 30), Qt::ScrollUpdate, Qt::ControlModifier);
    CHECK(screen_zoom(editor) > 1.02 && screen_zoom(editor) < 1.5);
    center_at_100();
  }

  // The left button still edits: a drag inside the box moves the box, and the view, zoomed
  // in, neither moves nor returns to Fit.
  {
    const QPointF middle = shown_middle();
    const patchy::OrientedBox box = book.scans[1].layout.spread;
    drag(editor, center, QPoint(30, 20), Qt::LeftButton);
    const patchy::OrientedBox moved = book.scans[1].layout.spread;
    CHECK(book.scans[1].user_edited);
    CHECK(close_to(moved.center_x - box.center_x, 30.0 / view_scale(editor), 0.5) &&
          close_to(moved.center_y - box.center_y, 20.0 / view_scale(editor), 0.5));
    CHECK(same_middle(shown_middle(), middle) && close_to(screen_zoom(editor), 1.0, 1e-9) && !view.fit->isChecked());
    // Tilt keeps the zoom too.
    tilt->setValue(2.0);
    QApplication::processEvents();
    CHECK(close_to(book.scans[1].layout.spread.angle_degrees, 2.0, 1e-9));
    CHECK(same_middle(shown_middle(), middle) && close_to(screen_zoom(editor), 1.0, 1e-9) && !view.fit->isChecked());
    tilt->setValue(0.0);
    QApplication::processEvents();
    // A press of another button during a box drag starts no pan, and the drag still ends.
    const patchy::OrientedBox start = book.scans[1].layout.spread;
    press(editor, center, Qt::LeftButton, Qt::LeftButton);
    press(editor, center, Qt::MiddleButton, Qt::LeftButton | Qt::MiddleButton);
    move(editor, center + QPoint(24, 0), Qt::LeftButton | Qt::MiddleButton);
    send_wheel(editor, center, 120);
    release(editor, center + QPoint(24, 0), Qt::MiddleButton, Qt::LeftButton);
    CHECK(same_middle(shown_middle(), middle) && close_to(screen_zoom(editor), 1.0, 1e-9));
    release(editor, center + QPoint(24, 0), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(close_to(book.scans[1].layout.spread.center_x - start.center_x, 24.0 / view_scale(editor), 0.5));
    // Nothing is stuck: a move with no button held moves neither the box nor the view.
    const patchy::OrientedBox dropped = book.scans[1].layout.spread;
    move(editor, center + QPoint(80, 60), Qt::NoButton);
    CHECK(book.scans[1].layout.spread.center_x == dropped.center_x && same_middle(shown_middle(), middle));
    // A left press during a pan starts no box drag, and the pan goes on.
    const QPointF origin = view_origin(editor);
    press(editor, center, Qt::RightButton, Qt::RightButton);
    press(editor, center, Qt::LeftButton, Qt::LeftButton | Qt::RightButton);
    move(editor, center + QPoint(-30, -10), Qt::LeftButton | Qt::RightButton);
    release(editor, center + QPoint(-30, -10), Qt::LeftButton, Qt::RightButton);
    release(editor, center + QPoint(-30, -10), Qt::RightButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(book.scans[1].layout.spread.center_x == dropped.center_x &&
          book.scans[1].layout.spread.center_y == dropped.center_y);
    CHECK(close_to(view_origin(editor).x(), origin.x() - 30.0, 1e-6) &&
          close_to(view_origin(editor).y(), origin.y() - 10.0, 1e-6));
  }
  // Resizing the window keeps the zoom.
  {
    dialog.resize(dialog.width() + 70, dialog.height() + 50);
    QApplication::processEvents();
    CHECK(close_to(screen_zoom(editor), 1.0, 1e-9) && !view.fit->isChecked());
  }

  // Another scan shown returns to Fit and lets the full scan go; so does Back to Next Pages.
  dialog.select_scan_for_editing(0);
  QApplication::processEvents();
  CHECK(at_fit() && detail_state(editor) == QStringLiteral("none") &&
        editor.property("bookScanDetailBytes").toLongLong() == 0);
  view.zoom_100->click();
  CHECK(wait_for_detail(editor));
  {
    // Scan 1 holds upright lines.
    const Lines own = read_lines(editor);
    CHECK(own.extreme > 0.97 && own.across > 0.9 && own.down < 0.02);
  }
  dialog.back_to_next_pages();
  QApplication::processEvents();
  CHECK(at_fit() && detail_state(editor) == QStringLiteral("none"));

  // A read that is no longer wanted is dropped: 100% on scan 2, and scan 1 shown before the
  // read comes back.
  {
    const int dropped = stale_loads(editor);
    view.zoom_100->click();
    CHECK(detail_state(editor) == QStringLiteral("loading"));
    dialog.select_scan_for_editing(0);
    CHECK(detail_state(editor) == QStringLiteral("none"));
    CHECK(process_events_until([&editor, dropped] { return stale_loads(editor) > dropped; }, 20000));
    CHECK(at_fit() && detail_state(editor) == QStringLiteral("none"));
    // The scan shown gets its own pixels, not the dropped ones: upright lines.
    view.zoom_100->click();
    CHECK(wait_for_detail(editor));
    const Lines own = read_lines(editor);
    CHECK(own.extreme > 0.97 && own.across > 0.9 && own.down < 0.02);
    dialog.back_to_next_pages();
  }

  // A changed turn returns to Fit, and the turned scan's own pixels are turned with it.
  view.zoom_100->click();
  CHECK(wait_for_detail(editor));
  turn_right->click();
  QApplication::processEvents();
  CHECK(book.scans[1].extra_turns == 1);
  CHECK(view.fit->isChecked() &&
        close_to(view_scale(editor), fit_scale(editor, scan_size.transposed()), 1e-9) &&
        detail_state(editor) == QStringLiteral("none"));
  view.zoom_100->click();
  CHECK(wait_for_detail(editor));
  {
    // Scan 2's flat lines stand upright now.
    const Lines own = read_lines(editor);
    CHECK(own.extreme > 0.97 && own.across > 0.9 && own.down < 0.02);
  }
  dialog.turn_selected_scan(3);
  QApplication::processEvents();
  CHECK(book.scans[1].extra_turns == 0 && at_fit());

  // A rescan while the full scan is being read: the scan file is replaced all the same, the
  // view returns to Fit, and the new scan's pixels are what the zoom then shows.
  {
    view.zoom_100->click();
    CHECK(detail_state(editor) == QStringLiteral("loading"));
    dialog.rescan_last();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.scans.size() == 2);
    CHECK(at_fit() && detail_state(editor) == QStringLiteral("none"));
    view.zoom_100->click();
    CHECK(wait_for_detail(editor));
    // The third image: upright lines, where the scan before it had flat ones.
    const Lines own = read_lines(editor);
    CHECK(own.extreme > 0.97 && own.across > 0.9 && own.down < 0.02);
  }

  // Space still scans while the view is zoomed in, and the new scan is fitted.
  {
    dialog.activateWindow();
    scan->setFocus();
    send_wheel(editor, center, 120);
    drag(editor, center, QPoint(-20, -20), Qt::RightButton);
    CHECK(dialog.focusWidget() == scan);
    QTest::keyClick(scan, Qt::Key_Space);
    CHECK(process_events_until([&dialog] { return dialog.scan_in_progress(); }, 2000));
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.scans.size() == 3);
    CHECK(at_fit() && detail_state(editor) == QStringLiteral("none"));
  }

  // Another step hides the editor: the full scan is let go, and read again when it is needed.
  view.zoom_100->click();
  CHECK(wait_for_detail(editor) && editor.property("bookScanDetailBytes").toLongLong() > 0);
  dialog.finish_scanning();
  QApplication::processEvents();
  CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Review);
  CHECK(detail_state(editor) == QStringLiteral("none") && editor.property("bookScanDetailBytes").toLongLong() == 0);
  dialog.reject();
}

// A scan larger than the memory the editor allows itself is kept reduced, with its halved
// copies inside the same bound.
void ui_book_scan_view_detail_is_bounded() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_zoom_bound_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_zoom_bound_project")) + QStringLiteral("/book");
  const QStringList files{write_page_scan(inputs, QStringLiteral("page-1.png"), true, 20)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "8x10");
  // The scan is 2400 x 3000 pixels of 4 bytes: 28.8 MB. 16 MB holds three quarters of its length.
  constexpr qint64 kBudget = 16LL * 1024 * 1024;
  const EnvGuard budget("PATCHY_BOOK_SCAN_DETAIL_BYTES", QByteArray::number(kBudget));
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_coverless_book(dialog, project) || !scan_next(dialog, 1)) {
    CHECK(false);
    return;
  }
  const View view(dialog, QStringLiteral("bookScanSpread"));
  CHECK(view.found());
  if (!view.found()) {
    return;
  }
  QWidget& editor = *view.editor;
  view.zoom_100->click();
  CHECK(wait_for_detail(editor));
  const double kept = editor.property("bookScanDetailScale").toDouble();
  // The square root of 16 / 28.8.
  CHECK(kept > 0.75 && kept < 0.77);
  const qint64 bytes = editor.property("bookScanDetailBytes").toLongLong();
  // The reduced scan fits the budget; its halved copies add at most a third.
  CHECK(bytes > kBudget / 2 && bytes <= kBudget + kBudget / 3 + 4096);
  // Still more than the screen-sized copy shows: the fine lines are not one flat gray.
  CHECK(close_to(screen_zoom(editor), 1.0, 1e-9) && !view.fit->isChecked());
  dialog.reject();
}

// The cover step's editor has the same zoom: the row, the wheel, the pan, and a spine line
// dragged with the left button while zoomed in.
void ui_book_scan_cover_view_zooms() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_zoom_cover_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_zoom_cover_project")) + QStringLiteral("/book");
  const QStringList files{write_cover_scan(inputs, QStringLiteral("cover.png"))};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "8x10");
  patchy::ui::BookScanDialog dialog(nullptr);
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.start_cover_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  const auto& book = dialog.project();
  const View view(dialog, QStringLiteral("bookScanCover"));
  auto* start = dialog.findChild<QPushButton*>(QStringLiteral("bookScanStartPagesButton"));
  CHECK(view.found() && start != nullptr && book.cover.has_value() &&
        dialog.step() == patchy::ui::BookScanDialog::Step::Cover);
  if (!view.found() || start == nullptr || !book.cover) {
    return;
  }
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(0);
  }
  QApplication::processEvents();
  QWidget& editor = *view.editor;
  const QSize scan_size(kBedW, kBedH);
  CHECK(view.fit->isChecked() && close_to(view_scale(editor), fit_scale(editor, scan_size), 1e-9));
  dialog.activateWindow();
  start->setFocus();
  QApplication::processEvents();
  CHECK(start->isDefault() && editor.focusPolicy() == Qt::NoFocus);
  for (QPushButton* button : {view.zoom_in, view.zoom_out, view.zoom_100, view.fit}) {
    CHECK(button->focusPolicy() == Qt::NoFocus && !button->autoDefault());
    QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, button->rect().center());
    CHECK(dialog.focusWidget() == start && start->isDefault());
  }
  CHECK(view.fit->isChecked() && close_to(view_scale(editor), fit_scale(editor, scan_size), 1e-9));
  // The wheel at the left spine line zooms in on it.
  const patchy::CoverLayout layout = book.cover->layout;
  const QPointF line(layout.outline.center_x + (layout.spine_left - 0.5) * layout.outline.width, layout.outline.center_y);
  const QPoint pointer = widget_point(editor, line).toPoint();
  for (int notch = 0; notch < 3; ++notch) {
    send_wheel(editor, pointer, 120);
  }
  CHECK(view_scale(editor) > fit_scale(editor, scan_size) * 1.3 && !view.fit->isChecked() && view.row_matches());
  // The line is still in view, near the pointer.
  const QPointF shown = widget_point(editor, line);
  CHECK(editor.rect().adjusted(20, 20, -20, -20).contains(shown.toPoint()));
  CHECK(close_to(shown.x(), pointer.x(), 12.0) && close_to(shown.y(), pointer.y(), 12.0));
  // Dragged with the left button, the line moves by what the pointer moves on the scan.
  const double scale = view_scale(editor);
  const auto shown_middle = [&editor] {
    return scan_point(editor, QPointF(editor.width() / 2.0, editor.height() / 2.0));
  };
  const QPointF middle = shown_middle();
  drag(editor, shown.toPoint(), QPoint(-18, 0), Qt::LeftButton);
  CHECK(book.cover->user_edited);
  CHECK(close_to((book.cover->layout.spine_left - layout.spine_left) * layout.outline.width, -18.0 / scale, 1.0));
  CHECK(close_to(view_scale(editor), scale, 1e-12) && close_to(shown_middle().x(), middle.x(), 1e-6) &&
        close_to(shown_middle().y(), middle.y(), 1e-6));
  // The right button moves the view; Fit shows the whole cover again.
  drag(editor, QPoint(editor.width() / 2, editor.height() / 2), QPoint(15, 10), Qt::RightButton);
  CHECK(close_to(shown_middle().x(), middle.x() - 15.0 / scale, 1e-6) &&
        close_to(shown_middle().y(), middle.y() - 10.0 / scale, 1e-6) && close_to(view_scale(editor), scale, 1e-12));
  patchy::test::ui::save_widget_artifact("ui_book_scan_zoom_cover_step", dialog);
  view.fit->click();
  CHECK(view.fit->isChecked() && close_to(view_scale(editor), fit_scale(editor, scan_size), 1e-9));
  dialog.reject();
}

// A pan repaints the scan on every move, so its moves coalesce: of a burst of queued moves
// only the newest is applied, and the view ends where the same moves sent one by one leave
// it (docs/interactive-previews-drag-coalescing.md, "Rule for new drags").
void ui_book_scan_view_pan_coalesces_queued_moves() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_zoom_pan_inputs"));
  const QStringList files{write_page_scan(inputs, QStringLiteral("page-1.png"), true, 20),
                          write_page_scan(inputs, QStringLiteral("page-2.png"), true, 20)};
  struct Result {
    QPointF start;
    QPointF after_burst;
    QPointF after_release;
    int coalesced{0};
    bool found{false};
  };
  int run_number = 0;
  const auto run = [&](bool queued) {
    Result result;
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_zoom_pan_project_%1").arg(++run_number)) +
                            QStringLiteral("/book");
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "8x10");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_coverless_book(dialog, project) || !scan_next(dialog, 1)) {
      return result;
    }
    const View view(dialog, QStringLiteral("bookScanSpread"));
    if (!view.found()) {
      return result;
    }
    result.found = true;
    QWidget& editor = *view.editor;
    view.zoom_100->click();
    QApplication::processEvents();
    result.start = view_origin(editor);
    const QPoint from(editor.width() / 2, editor.height() / 2);
    const auto deliver = [&editor](QPoint position) {
      QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(editor.mapToGlobal(position)), Qt::NoButton,
                        Qt::RightButton, Qt::NoModifier);
      QApplication::sendEvent(&editor, &event);
    };
    patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
    const auto restore = qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
    send_mouse(editor, QEvent::MouseButtonPress, from, Qt::RightButton, Qt::RightButton);
    const int before = patchy::ui::slider_drag_moves_coalesced_for_testing();
    for (int step = 1; step <= 30; ++step) {
      deliver(from - QPoint(step * 3, step * 2));
    }
    process_events_for(50);
    result.after_burst = view_origin(editor);
    deliver(from - QPoint(100, 70));   // applied, opens a pass
    deliver(from - QPoint(110, 80));   // recorded when queued
    result.coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
    send_mouse(editor, QEvent::MouseButtonRelease, from - QPoint(110, 80), Qt::RightButton, Qt::NoButton);
    process_events_for(20);
    result.after_release = view_origin(editor);
    dialog.reject();
    return result;
  };
  const Result sent = run(false);
  const Result queued = run(true);
  CHECK(sent.found && queued.found);
  if (!sent.found || !queued.found) {
    return;
  }
  CHECK(sent.coalesced == 0);
  CHECK(queued.coalesced == 30);  // 29 of the burst, and the move right before the release
  CHECK(close_to(sent.after_burst.x(), sent.start.x() - 90.0, 1e-6) &&
        close_to(sent.after_burst.y(), sent.start.y() - 60.0, 1e-6));
  CHECK(queued.start == sent.start && queued.after_burst == sent.after_burst);
  CHECK(close_to(sent.after_release.x(), sent.start.x() - 110.0, 1e-6) &&
        close_to(sent.after_release.y(), sent.start.y() - 80.0, 1e-6));
  CHECK(queued.after_release == sent.after_release);
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_zoom_ui_tests() {
  return {
      {"ui_book_scan_view_zooms_and_pans", ui_book_scan_view_zooms_and_pans},
      {"ui_book_scan_view_detail_is_bounded", ui_book_scan_view_detail_is_bounded},
      {"ui_book_scan_cover_view_zooms", ui_book_scan_cover_view_zooms},
      {"ui_book_scan_view_pan_coalesces_queued_moves", ui_book_scan_view_pan_coalesces_queued_moves},
  };
}
