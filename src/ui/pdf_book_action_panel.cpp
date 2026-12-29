#include "ui/pdf_book_action_panel.hpp"

#include "ui/theme_palette.hpp"

#include <QFont>
#include <QFontMetricsF>
#include <QLabel>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace patchy::ui {

namespace {

constexpr int kPanelWidth = 300;
constexpr double kSheetHeight = 62.0;
constexpr double kLineOverhang = 5.0;  // how far a fold or cut line sticks out of the sheet
constexpr double kArrowWidth = 26.0;
constexpr double kCaptionHeight = 18.0;
constexpr double kPageOffset = 3.0;  // the pages showing under a finished book

struct Inks {
  QColor line;
  QColor paper;
  QColor cover;
  QColor cover_text;
};

void draw_page(QPainter& painter, const Inks& inks, const QRectF& rect, const QString& number, bool cover) {
  painter.setPen(QPen(inks.line, 1.0));
  painter.setBrush(cover ? inks.cover : inks.paper);
  painter.drawRect(rect);
  if (!number.isEmpty()) {
    painter.setPen(cover ? inks.cover_text : inks.line);
    painter.drawText(rect, Qt::AlignCenter, number);
  }
}

void draw_arrow_head(QPainter& painter, const Inks& inks, QPointF tip, QPointF direction) {
  const double length = std::hypot(direction.x(), direction.y());
  const QPointF along = direction / length * 6.0;
  const QPointF across(-along.y() * 0.6, along.x() * 0.6);
  painter.setPen(Qt::NoPen);
  painter.setBrush(inks.line);
  painter.drawPolygon(QPolygonF({tip, tip - along + across, tip - along - across}));
}

void draw_step_arrow(QPainter& painter, const Inks& inks, double x, double middle) {
  painter.setPen(QPen(inks.line, 1.5));
  painter.drawLine(QPointF(x + 5.0, middle), QPointF(x + kArrowWidth - 9.0, middle));
  draw_arrow_head(painter, inks, {x + kArrowWidth - 5.0, middle}, {1.0, 0.0});
}

// A book lying with its front cover up: the pages under it show at the open edge, the bound edge
// is a heavy line. `groups` draws that many folded groups on top of each other.
void draw_book(QPainter& painter, const Inks& inks, const QRectF& cover, const QString& number, bool spine_right,
               int groups) {
  const double away = spine_right ? -kPageOffset : kPageOffset;
  for (int under = groups; under >= 1; --under) {
    draw_page(painter, inks, cover.translated(groups > 1 ? 0.0 : away, kPageOffset * under), {}, false);
  }
  draw_page(painter, inks, cover, number, true);
  const double spine = spine_right ? cover.right() : cover.left();
  painter.setPen(QPen(inks.line, 4.0, Qt::SolidLine, Qt::FlatCap));
  painter.drawLine(QPointF(spine, cover.top() - 0.5), QPointF(spine, cover.bottom() + 0.5 + kPageOffset * (groups - 1)));
}

}  // namespace

BookActionDiagram::BookActionDiagram(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("pdfBookPrintActionDiagram"));
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize BookActionDiagram::sizeHint() const {
  return {kPanelWidth, static_cast<int>(kSheetHeight + 2.0 * kLineOverhang + kCaptionHeight + 2.0)};
}

void BookActionDiagram::set_picture(BookActionPicture picture) {
  if (picture != picture_) {
    picture_ = std::move(picture);
    update();
  }
}

void BookActionDiagram::paintEvent(QPaintEvent* /*event*/) {
  const int columns = std::max(1, picture_.columns);
  const int rows = std::max(1, static_cast<int>(picture_.cells.size()) / columns);
  if (static_cast<int>(picture_.cells.size()) != columns * rows) {
    return;
  }
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Inks inks{theme().text_primary, theme().field_bg, theme().accent, theme().text_on_accent};
  const bool zine = picture_.style == BookPrintStyle::MiniZine;
  const bool cut = picture_.style == BookPrintStyle::CutAndStack;
  QFont font = painter.font();
  font.setPixelSize(zine ? 11 : 15);
  font.setBold(true);
  painter.setFont(font);

  const double sheet_width = kSheetHeight * std::clamp(picture_.sheet_aspect, 1.0, 1.7);
  const double half = sheet_width / 2.0;
  const double cell_width = sheet_width / columns;
  const double cell_height = kSheetHeight / rows;
  const double gap = 14.0;
  const double cross = zine ? 44.0 : 0.0;
  const double book_width = zine ? cell_width * 1.2 : half;
  const double book_height = zine ? cell_height * 1.2 : kSheetHeight;
  const double middle_stage = cut ? kArrowWidth + sheet_width + gap : zine ? kArrowWidth + cross : 0.0;
  const double total = sheet_width + middle_stage + kArrowWidth + book_width + kPageOffset;
  const double fit = std::min(1.0, (width() - 4.0) / total);
  painter.translate((width() - total * fit) / 2.0, kLineOverhang + 1.0);
  painter.scale(fit, fit);
  const double middle = kSheetHeight / 2.0;

  // Sheet 1, first side up: one piece of paper, so nothing but the fold or the cut parts its pages.
  for (int cell = 0; cell < columns * rows; ++cell) {
    const QRectF rect(cell % columns * cell_width, cell / columns * cell_height, cell_width, cell_height);
    const bool cover = cell == picture_.cover_cell;
    painter.fillRect(rect, cover ? inks.cover : inks.paper);
    painter.setPen(cover ? inks.cover_text : inks.line);
    painter.save();
    painter.translate(rect.center());
    painter.rotate(zine && cell < columns ? 180.0 : 0.0);  // the zine's top row prints upside down
    painter.drawText(QRectF(-cell_width / 2.0, -cell_height / 2.0, cell_width, cell_height), Qt::AlignCenter,
                     picture_.cells[static_cast<std::size_t>(cell)]);
    painter.restore();
  }
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(inks.line, 1.0));
  painter.drawRect(QRectF(0.0, 0.0, sheet_width, kSheetHeight));
  QPen fold_pen(inks.line, zine ? 1.0 : 2.0, Qt::CustomDashLine, Qt::FlatCap);
  fold_pen.setDashPattern(zine ? QList<qreal>{3.0, 3.0} : QList<qreal>{3.0, 2.0});
  const QPen cut_pen(inks.line, 3.0, Qt::SolidLine, Qt::FlatCap);
  if (zine) {
    painter.setPen(fold_pen);
    for (int column = 1; column < columns; ++column) {
      painter.drawLine(QPointF(column * cell_width, 0.0), QPointF(column * cell_width, kSheetHeight));
    }
    painter.drawLine(QPointF(0.0, middle), QPointF(sheet_width, middle));
    painter.setPen(cut_pen);
    painter.drawLine(QPointF(cell_width, middle), QPointF(3.0 * cell_width, middle));
  } else {
    painter.setPen(cut ? cut_pen : fold_pen);
    painter.drawLine(QPointF(half, -kLineOverhang), QPointF(half, kSheetHeight + kLineOverhang));
  }
  QFont small = font;
  small.setPixelSize(11);
  small.setBold(false);
  const QString caption = cut || zine ? QObject::tr("Cut here") : QObject::tr("Fold here");
  // Under the line; a long translation may reach out on both sides, as far as the widget goes.
  const double caption_width = QFontMetricsF(small).horizontalAdvance(caption) + 2.0;
  const double left_end = -(width() - total * fit) / 2.0 / fit;
  painter.setFont(small);
  painter.setPen(inks.line);
  painter.drawText(QRectF(std::max(left_end, half - caption_width / 2.0), kSheetHeight + kLineOverhang, caption_width,
                          kCaptionHeight),
                   Qt::AlignHCenter | Qt::AlignTop, caption);
  painter.setFont(font);
  double x = sheet_width;

  if (cut) {
    // The two piles, and the right-hand one going under the left-hand one.
    draw_step_arrow(painter, inks, x, middle);
    x += kArrowWidth;
    draw_page(painter, inks, {x, 0.0, half, kSheetHeight}, picture_.cells.front(), picture_.cover_cell == 0);
    draw_page(painter, inks, {x + half + gap, 0.0, half, kSheetHeight}, picture_.cells.back(),
              picture_.cover_cell == 1);
    const double from = x + half + gap + half / 2.0;
    const double to = x + half / 2.0;
    const double below = kSheetHeight + 15.0;
    QPainterPath path(QPointF(from, kSheetHeight + 2.0));
    path.cubicTo(QPointF(from, below), QPointF(to, below), QPointF(to, kSheetHeight + 7.0));
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(inks.line, 1.5));
    painter.drawPath(path);
    draw_arrow_head(painter, inks, {to, kSheetHeight + 2.0}, {0.0, -1.0});
    x += sheet_width + gap;
  } else if (zine) {
    // The cross the cut opens into, seen from above.
    draw_step_arrow(painter, inks, x, middle);
    x += kArrowWidth;
    painter.setPen(QPen(inks.line, 3.0, Qt::SolidLine, Qt::RoundCap));
    const QPointF centre(x + cross / 2.0, middle);
    const double reach = cross / 2.0 - 3.0;
    painter.drawLine(centre - QPointF(reach, 0.0), centre + QPointF(reach, 0.0));
    painter.drawLine(centre - QPointF(0.0, reach), centre + QPointF(0.0, reach));
    x += cross;
  }
  draw_step_arrow(painter, inks, x, middle);
  x += kArrowWidth + (picture_.right_to_left ? kPageOffset : 0.0);
  draw_book(painter, inks, {x, middle - book_height / 2.0, book_width, book_height},
            picture_.cells[static_cast<std::size_t>(std::clamp(picture_.cover_cell, 0, columns * rows - 1))],
            picture_.right_to_left, picture_.style == BookPrintStyle::Signatures ? 3 : 1);
}

BookActionPanel::BookActionPanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("pdfBookPrintActionPanel"));
  setFixedWidth(kPanelWidth);
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);
  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("pdfBookPrintActionTitle"));
  title_->setWordWrap(true);
  title_->setTextFormat(Qt::RichText);
  diagram_ = new BookActionDiagram(this);
  details_ = new QLabel(this);
  details_->setObjectName(QStringLiteral("pdfBookPrintActionDetails"));
  details_->setWordWrap(true);
  details_->setTextFormat(Qt::PlainText);
  column->addWidget(title_);
  column->addWidget(diagram_);
  column->addWidget(details_);
  column->addStretch(1);
}

void BookActionPanel::set_action(const QString& title, const QStringList& details, BookActionPicture picture) {
  title_->setText(QStringLiteral("<b>") + title.toHtmlEscaped() + QStringLiteral("</b>"));
  title_->setAccessibleName(title);
  details_->setText(details.join(QLatin1Char('\n')));
  diagram_->setAccessibleName(title);
  diagram_->set_picture(std::move(picture));
  // The wrapped text is never cut off, however small the dialog.
  ensurePolished();
  setMinimumHeight(layout()->totalHeightForWidth(kPanelWidth));
}

}  // namespace patchy::ui
