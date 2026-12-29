#pragma once

// Checks that the - and + buttons of a number field can be seen and clicked. A field without the
// shared button style (dialog_spinbox_button_style) looks and works in the suite's own style, but
// Windows 11's draws its buttons as dots and lays the text box over the raise button, so a test
// runs these under WindowsStyleScope and clicks for real, through whatever widget lies on top.

#include "ui/app_style.hpp"
#include "ui_test_support.hpp"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QFontMetrics>
#include <QLineEdit>
#include <QPoint>
#include <QRect>
#include <QSpinBox>
#include <QString>
#include <QStringList>
#include <QStyleFactory>
#include <QStyleOptionFrame>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace patchy::test::ui {

// The style the app has on Windows 11. Where Qt has no such style the suite's own stays, and the
// log says so: a development build finds it only with QT_PLUGIN_PATH set to the Qt kit's plugins
// folder (docs/visual-qa.md, "Base style and palette in captures").
class WindowsStyleScope {
 public:
  WindowsStyleScope() : active_(QStyleFactory::keys().contains(QStringLiteral("windows11"), Qt::CaseInsensitive)) {
    if (active_) {
      QApplication::setStyle(new patchy::ui::AppStyle(QStyleFactory::create(QStringLiteral("windows11"))));
    } else {
      std::fprintf(stderr, "  note: no Windows 11 style here, checked in the suite's own\n");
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

// `value` as `spin` writes it (QSpinBox keeps its own textFromValue to itself).
inline QString spin_text(const QSpinBox& spin, int value) {
  return spin.prefix() + QString::number(value) + spin.suffix();
}
inline QString spin_text(const QDoubleSpinBox& spin, double value) {
  return spin.prefix() + spin.textFromValue(value) + spin.suffix();
}

// The numbers that do not fit in the room `spin` leaves beside its buttons: the one it shows, its
// smallest and its largest. Empty when all three do.
template <typename Spin>
QStringList spin_number_fit_problems(const Spin& spin) {
  const auto* edit = spin.template findChild<QLineEdit*>();
  if (edit == nullptr) {
    return {QStringLiteral("no text box")};
  }
  // The style may keep room inside the text box (Windows 11's does), and QLineEdit keeps 2 px
  // free on each side of its text.
  QStyleOptionFrame frame;
  frame.initFrom(edit);
  const QRect inside = edit->style()->subElementRect(QStyle::SE_LineEditContents, &frame, edit);
  const SpinButtonRects rects = spin_button_rects(spin);
  const int room =
      std::min(inside.right() + 1, std::min(rects.up.left(), rects.down.left()) - edit->x()) - inside.left() - 4;
  QStringList problems;
  for (const QString& text : {spin.text(), spin_text(spin, spin.minimum()), spin_text(spin, spin.maximum())}) {
    if (const int needs = edit->fontMetrics().horizontalAdvance(text); needs > room) {
      problems << QStringLiteral("shows '%1' in %2 px of the %3 it needs").arg(text).arg(room).arg(needs);
    }
  }
  return problems;
}

// One line per thing wrong with `spin` (shown in `window`, with room for a step up): the
// buttons' size and place, a number that does not fit beside them, and a real click on + and
// then on - that does not step the value there and back. `tolerance` is for a field that rounds
// what it is given to what it can store.
template <typename Spin>
QStringList spin_button_click_problems(QWidget& window, Spin* spin, const QString& name, double tolerance = 1e-9) {
  if (spin == nullptr || !spin->isVisible() || !spin->isEnabled()) {
    return {name + QStringLiteral(": not there, hidden or disabled")};
  }
  QStringList problems;
  const auto add = [&](const QString& problem) { problems << name + QStringLiteral(": ") + problem; };
  const SpinButtonRects rects = spin_button_rects(*spin);
  if (const QString placed = spin_button_problem(*spin); !placed.isEmpty()) {
    add(placed);
  }
  for (const QString& problem : spin_number_fit_problems(*spin)) {
    add(problem);
  }
  const double before = spin->value();
  const auto click = [&](const QRect& button, const char* label, double expected) {
    click_widget_like_a_user(window, spin->mapTo(&window, button.center()));
    QApplication::processEvents();
    const double after = spin->value();
    if (std::abs(after - expected) > tolerance) {
      add(QStringLiteral("a click on %1 gives %2, not %3").arg(QLatin1String(label)).arg(after).arg(expected));
    }
  };
  click(rects.up, "+", before + spin->singleStep());
  click(rects.down, "-", before);
  return problems;
}

// Prints what was found, for the test's log.
inline void print_spin_button_problems(const QStringList& problems) {
  for (const QString& problem : problems) {
    std::fprintf(stderr, "  %s\n", problem.toUtf8().constData());
  }
}

}  // namespace patchy::test::ui
