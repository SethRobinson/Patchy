#include "ui/pdf_book_steps_view.hpp"

#include "ui/theme_palette.hpp"
#include "ui/title_button_group_box.hpp"

#include <QApplication>
#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QPen>
#include <QScrollBar>
#include <QStyle>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <utility>

namespace patchy::ui {

namespace {

constexpr double kGap = 8.0;
constexpr double kPadding = 8.0;
constexpr double kBadge = 22.0;
constexpr double kLeastCardWidth = 186.0;
constexpr double kMostCardWidth = 300.0;
constexpr double kPictureAspect = 0.62;  // of book_picture_size()

// The colors around the drawings.
struct CardInks {
  BookPictureInks picture;
  QColor card;
  QColor border;
  QColor text;
  QColor muted;
  QColor badge;
  QColor badge_text;
};

CardInks theme_card_inks() {
  CardInks inks;
  inks.picture = theme_book_picture_inks();
  inks.card = inks.picture.ground;
  inks.border = theme().panel_inset_border;
  inks.text = theme().text_primary;
  inks.muted = theme().text_secondary;
  inks.badge = theme().text_primary;
  inks.badge_text = inks.card;
  return inks;
}

CardInks printed_card_inks() {
  CardInks inks;
  inks.picture = printed_book_picture_inks();
  inks.card = inks.picture.paper;
  inks.border = inks.picture.faint;
  inks.text = inks.picture.ink;
  inks.muted = inks.picture.ink;
  inks.badge = inks.picture.ink;
  inks.badge_text = inks.picture.paper;
  return inks;
}

// Lays `text` out in `width`, one paragraph per line of it, and paints it when there is a
// painter. A word longer than the line breaks rather than running out of its card. Returns the
// height.
double flow_text(QPainter* painter, const QString& text, const QFont& font, QPointF at, double width,
                 const QColor& color = {}) {
  double y = 0.0;
  for (const QString& paragraph : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    if (y > 0.0) {
      y += QFontMetricsF(font).height() * 0.2;
    }
    QTextLayout layout(paragraph, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    option.setTextDirection(paragraph.isRightToLeft() ? Qt::RightToLeft : Qt::LeftToRight);
    option.setAlignment(paragraph.isRightToLeft() ? Qt::AlignRight | Qt::AlignAbsolute : Qt::AlignLeft);
    layout.setTextOption(option);
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
      line.setLineWidth(width);
      line.setPosition({0.0, y});
      y += line.height();
    }
    layout.endLayout();
    if (painter != nullptr) {
      painter->setPen(color);
      layout.draw(painter, at);
    }
  }
  return y;
}

double text_height(const QString& text, const QFont& font, double width) {
  return text.isEmpty() ? 0.0 : flow_text(nullptr, text, font, {}, std::max(1.0, width));
}

double tips_height(const BookAssemblyGuide& guide, const BookStepsType& type, double width) {
  const double inner = width - 2.0 * kPadding * type.unit;
  const double indent = QFontMetricsF(type.hint).horizontalAdvance(QStringLiteral("\u2022 "));
  double height = text_height(QObject::tr("Good to know"), type.title, inner);
  for (const QString& tip : guide.tips) {
    height += 3.0 * type.unit + text_height(tip, type.hint, inner - indent);
  }
  return height + 2.0 * kPadding * type.unit;
}

void paint_card_frame(QPainter& painter, const QRectF& frame, const CardInks& inks, double unit) {
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(inks.border, unit));
  painter.setBrush(inks.card);
  const double half = unit / 2.0;
  painter.drawRoundedRect(frame.adjusted(half, half, -half, -half), 5.0 * unit, 5.0 * unit);
}

void paint_card(QPainter& painter, const BookAssemblyStep& step, int number,
                const std::vector<BookPictureShape>& shapes, const BookStepsLayout::Card& card,
                const BookStepsType& type, const CardInks& inks) {
  paint_card_frame(painter, card.frame, inks, type.unit);
  painter.setPen(Qt::NoPen);
  painter.setBrush(inks.badge);
  painter.drawEllipse(card.badge);
  painter.setPen(inks.badge_text);
  painter.setFont(type.title);
  painter.drawText(card.badge, Qt::AlignCenter, QString::number(number));
  flow_text(&painter, step.title, type.title, card.title.topLeft(), card.title.width(), inks.text);
  paint_book_picture(painter, card.picture, shapes, inks.picture);
  flow_text(&painter, step.hint, type.hint, card.hint.topLeft(), card.hint.width(), inks.muted);
}

void paint_tips(QPainter& painter, const BookAssemblyGuide& guide, const QRectF& frame, const BookStepsType& type,
                const CardInks& inks) {
  const double padding = kPadding * type.unit;
  const double inner = frame.width() - 2.0 * padding;
  const QString bullet = QStringLiteral("\u2022");
  const double indent = QFontMetricsF(type.hint).horizontalAdvance(bullet + QLatin1Char(' '));
  QPointF at = frame.topLeft() + QPointF(padding, padding);
  const QString heading = QObject::tr("Good to know");
  at.ry() += flow_text(&painter, heading, type.title, at, inner, inks.text);
  for (const QString& tip : guide.tips) {
    at.ry() += 3.0 * type.unit;
    const bool right_to_left = tip.isRightToLeft();
    flow_text(&painter, bullet, type.hint, at + QPointF(right_to_left ? inner - indent * 0.6 : 0.0, 0.0), indent,
              inks.muted);
    at.ry() += flow_text(&painter, tip, type.hint, at + QPointF(right_to_left ? 0.0 : indent, 0.0), inner - indent,
                         inks.muted);
  }
}

QString symbol_text(BookShape symbol) {
  switch (symbol) {
    case BookShape::Cut:
      return QObject::tr("Cut here");
    case BookShape::Fold:
      return QObject::tr("Fold here");
    default:
      return QObject::tr("Front cover");
  }
}

// Cover stands for the tint; the lines come first.
std::vector<BookShape> used_symbols(const BookAssemblyGuide& guide) {
  bool cut = false;
  bool fold = false;
  bool cover = false;
  for (const BookAssemblyStep& step : guide.steps) {
    for (const BookPictureShape& shape : book_picture_shapes(step.picture)) {
      cut = cut || shape.shape == BookShape::Cut;
      fold = fold || shape.shape == BookShape::Fold;
      cover = cover || (shape.shape == BookShape::Page && shape.cover);
    }
  }
  std::vector<BookShape> symbols;
  if (cut) {
    symbols.push_back(BookShape::Cut);
  }
  if (fold) {
    symbols.push_back(BookShape::Fold);
  }
  if (cover) {
    symbols.push_back(BookShape::Page);
  }
  return symbols;
}

double symbol_width(BookShape symbol, double height) {
  switch (symbol) {
    case BookShape::Cut:
      return height * 3.2;
    case BookShape::Fold:
      return height * 1.9;
    default:
      return height * 0.8;
  }
}

// Paints the key from `left`, or only measures it. Returns its width.
double flow_key(QPainter* painter, const std::vector<BookShape>& symbols, const QFont& font, double unit, double left,
                double top, double height, const BookPictureInks& inks) {
  const QFontMetricsF metrics(font);
  const double symbol_height = 13.0 * unit;
  double x = left;
  for (const BookShape symbol : symbols) {
    if (x > left) {
      x += 14.0 * unit;
    }
    const double width = symbol_width(symbol, symbol_height);
    const QString text = symbol_text(symbol);
    const double advance = std::ceil(metrics.horizontalAdvance(text)) + 1.0;
    if (painter != nullptr) {
      paint_book_picture_symbol(*painter, {x, top + (height - symbol_height) / 2.0, width, symbol_height}, symbol,
                                inks);
      painter->setFont(font);
      painter->setPen(inks.line);
      painter->drawText(QRectF(x + width + 5.0 * unit, top, advance, height), Qt::AlignVCenter | Qt::AlignLeft, text);
    }
    x += width + 5.0 * unit + advance;
  }
  return x - left;
}

BookStepsType dialog_type(const QWidget& widget) {
  BookStepsType type;
  type.hint = widget.font();
  type.title = type.hint;
  type.title.setBold(true);
  type.action = type.title;
  return type;
}

}  // namespace

BookStepsLayout layout_book_steps(const BookAssemblyGuide& guide, const BookStepsType& type, double width,
                                  int columns) {
  BookStepsLayout layout;
  layout.columns = std::max(1, columns);
  const double gap = kGap * type.unit;
  const double padding = kPadding * type.unit;
  const double card_width = (width - gap * (layout.columns - 1)) / layout.columns;
  const double inner = card_width - 2.0 * padding;
  const double badge = std::max(kBadge * type.unit, QFontMetricsF(type.title).height() * 1.25);
  const double title_left = badge + 7.0 * type.unit;
  // The mark that opens the longer text stands at the end of the title.
  const double title_width = inner - title_left - 18.0 * type.unit;
  const int count = static_cast<int>(guide.steps.size());
  double y = 0.0;
  for (int first = 0; first < count; first += layout.columns) {
    const int in_row = std::min(layout.columns, count - first);
    double title_height = badge;
    double hint_height = 0.0;
    for (int index = first; index < first + in_row; ++index) {
      const BookAssemblyStep& step = guide.steps[static_cast<std::size_t>(index)];
      title_height = std::max(title_height, text_height(step.title, type.title, title_width));
      hint_height = std::max(hint_height, text_height(step.hint, type.hint, inner));
    }
    const double picture_height = inner * kPictureAspect;
    double row_height = 2.0 * padding + title_height + 5.0 * type.unit + picture_height +
                        (hint_height > 0.0 ? 5.0 * type.unit + hint_height : 0.0);
    // The tips take the end of the last row when they fit beside its cards.
    const int left_over = layout.columns - in_row;
    if (first + in_row == count && left_over > 0 && !guide.tips.isEmpty()) {
      const double tips_left = in_row * (card_width + gap);
      const double height = tips_height(guide, type, width - tips_left);
      if (height <= row_height * 1.12) {
        row_height = std::max(row_height, height);
        layout.tips = {tips_left, y, width - tips_left, row_height};
      }
    }
    for (int column = 0; column < in_row; ++column) {
      const BookAssemblyStep& step = guide.steps[static_cast<std::size_t>(first + column)];
      BookStepsLayout::Card card;
      card.frame = {column * (card_width + gap), y, card_width, row_height};
      const QPointF at = card.frame.topLeft() + QPointF(padding, padding);
      card.badge = {at.x(), at.y(), badge, badge};
      const double own_title = text_height(step.title, type.title, title_width);
      card.title = {at.x() + title_left, at.y() + std::max(0.0, (badge - own_title) / 2.0), title_width, own_title};
      card.picture = {at.x(), at.y() + title_height + 5.0 * type.unit, inner, picture_height};
      card.hint = {at.x(), card.picture.bottom() + 5.0 * type.unit, inner,
                   text_height(step.hint, type.hint, inner)};
      layout.cards.push_back(card);
    }
    y += row_height + gap;
  }
  if (!guide.tips.isEmpty() && layout.tips.isEmpty()) {
    layout.tips = {0.0, y, width, tips_height(guide, type, width)};
    y += layout.tips.height() + gap;
  }
  layout.height = std::max(0.0, y - gap);
  return layout;
}

// --- The dialog ---

// One step. A widget of its own, so a screen reader and a tooltip can name it.
class BookStepCard final : public QWidget {
public:
  explicit BookStepCard(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pdfBookPrintStepCard"));
  }

  void set_step(const BookAssemblyStep& step, int number) {
    if (number_ == number && step_ == step) {
      return;
    }
    step_ = step;
    number_ = number;
    shapes_ = book_picture_shapes(step_.picture);
    QStringList more = step_.hint.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    setAccessibleName(QStringLiteral("%1. %2").arg(number).arg(step_.title));
    setAccessibleDescription((more + step_.description).join(QLatin1Char('\n')));
    delete more_;
    more_ = nullptr;
    if (!step_.description.isEmpty()) {
      more_ = make_info_tip_mark(this, QStringLiteral("pdfBookPrintStepMore"),
                                 step_.description.join(QLatin1Char('\n')), step_.title, false);
      more_->show();
    }
    update();
  }

  void place(const BookStepsLayout::Card& card, const BookStepsType& type) {
    const QRect frame = card.frame.toAlignedRect();
    card_ = card;
    const QPointF origin(frame.topLeft());
    for (QRectF* part : {&card_.frame, &card_.badge, &card_.title, &card_.picture, &card_.hint}) {
      part->translate(-origin);
    }
    type_ = type;
    setGeometry(frame);
    if (more_ != nullptr) {
      more_->move(static_cast<int>(card_.frame.right()) - more_->width() - 6,
                  static_cast<int>(card_.badge.center().y()) - more_->height() / 2);
    }
    update();
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    paint_card(painter, step_, number_, shapes_, card_, type_, theme_card_inks());
  }

private:
  BookAssemblyStep step_;
  int number_{0};
  std::vector<BookPictureShape> shapes_;
  BookStepsLayout::Card card_;
  BookStepsType type_;
  InfoMarkButton* more_{nullptr};
};

namespace {

class BookTipsCard final : public QWidget {
public:
  BookTipsCard(QWidget* parent, const BookAssemblyGuide& guide) : QWidget(parent), guide_(guide) {
    setObjectName(QStringLiteral("pdfBookPrintStepTips"));
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    const BookStepsType type = dialog_type(*parentWidget());
    const CardInks inks = theme_card_inks();
    paint_card_frame(painter, rect(), inks, type.unit);
    paint_tips(painter, guide_, rect(), type, inks);
  }

private:
  const BookAssemblyGuide& guide_;
};

}  // namespace

class BookStepsContent final : public QWidget {
public:
  explicit BookStepsContent(BookStepsView& view) : view_(view) {
    setObjectName(QStringLiteral("pdfBookPrintStepsContent"));
  }

protected:
  void changeEvent(QEvent* event) override {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
      view_.fit_cards();
    }
  }

private:
  BookStepsView& view_;
};

BookStepsView::BookStepsView(QWidget* parent) : QScrollArea(parent) {
  setObjectName(QStringLiteral("pdfBookPrintStepsView"));
  setAccessibleName(QObject::tr("Putting the book together"));
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  content_ = new BookStepsContent(*this);
  tips_ = new BookTipsCard(content_, guide_);
  tips_->hide();
  setWidget(content_);
  // The cards stand on the dialog itself.
  viewport()->setAutoFillBackground(false);
  content_->setAutoFillBackground(false);
}

int BookStepsView::columns_for_width(int width) const {
  // Letters larger than usual need wider cards.
  const double scale = std::max(1.0, QFontMetricsF(content_->font()).height() / 17.0);
  const auto fitting = [&](double card) { return static_cast<int>((width + kGap) / (card * scale + kGap)); };
  const int count = std::max(1, static_cast<int>(guide_.steps.size()));
  const int most = std::max(1, fitting(kLeastCardWidth));
  // Wide enough for every step in one row: no more columns than that, or than the largest
  // drawing worth having needs.
  return std::clamp(count, std::min(most, fitting(kMostCardWidth)), most);
}

int BookStepsView::height_for_width(int width) const {
  return static_cast<int>(
      std::ceil(layout_book_steps(guide_, dialog_type(*content_), width, columns_for_width(width)).height));
}

QSize BookStepsView::sizeHint() const {
  const int letters = fontMetrics().height();
  return QSize(600, height_for_width(600)).boundedTo(QSize(36 * letters, 24 * letters));
}

// The widest cards that show without scrolling, else cards beside the scroll bar. Not left to
// setWidgetResizable: that keeps a bar the cards no longer need whenever the narrower ones beside
// it are higher than the room.
void BookStepsView::fit_cards() {
  if (content_ == nullptr || cards_.size() != guide_.steps.size()) {
    return;
  }
  const QSize room = maximumViewportSize();
  const int beside_bar = std::max(1, room.width() - verticalScrollBar()->sizeHint().width());
  int width = std::max(1, room.width());
  int height = height_for_width(width);
  if (height > room.height()) {
    const int least = height_for_width(beside_bar);
    while (least <= room.height() && height > room.height() && width > beside_bar) {
      height = height_for_width(--width);
    }
    if (height > room.height()) {
      width = beside_bar;
      height = least;
    }
  }
  content_->resize(width, height);
  place_cards();
  limit_height();
}

void BookStepsView::place_cards() {
  const BookStepsType type = dialog_type(*content_);
  layout_ = layout_book_steps(guide_, type, content_->width(), columns_for_width(content_->width()));
  for (std::size_t index = 0; index < cards_.size(); ++index) {
    cards_[index]->place(layout_.cards[index], type);
  }
  tips_->setVisible(!guide_.tips.isEmpty());
  tips_->setGeometry(layout_.tips.toAlignedRect());
  tips_->update();
}

void BookStepsView::set_guide(BookAssemblyGuide guide) {
  if (guide == guide_) {
    return;
  }
  const bool same_steps =
      guide.action == guide_.action && std::equal(guide.steps.begin(), guide.steps.end(), guide_.steps.begin(),
                                                  guide_.steps.end(), [](const auto& left, const auto& right) {
                                                    return left.picture.scene == right.picture.scene;
                                                  });
  const int place = same_steps ? verticalScrollBar()->value() : 0;
  guide_ = std::move(guide);
  while (cards_.size() > guide_.steps.size()) {
    delete cards_.back();
    cards_.pop_back();
  }
  while (cards_.size() < guide_.steps.size()) {
    cards_.push_back(new BookStepCard(content_));
    cards_.back()->show();
  }
  for (std::size_t index = 0; index < cards_.size(); ++index) {
    cards_[index]->set_step(guide_.steps[index], static_cast<int>(index) + 1);
  }
  tips_->setAccessibleName(QObject::tr("Good to know"));
  tips_->setAccessibleDescription(guide_.tips.join(QLatin1Char('\n')));
  fit_cards();
  updateGeometry();
  verticalScrollBar()->setValue(place);
}

// Never higher than the cards: what is left over goes to the sheet previews.
void BookStepsView::limit_height() {
  const int wanted = height_for_width(std::max(1, width())) + 2 * frameWidth();
  setMaximumHeight(std::max(minimumHeight(), wanted));
}

void BookStepsView::resizeEvent(QResizeEvent* event) {
  QScrollArea::resizeEvent(event);
  fit_cards();
}

void BookStepsView::changeEvent(QEvent* event) {
  QScrollArea::changeEvent(event);
  if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
    fit_cards();
    updateGeometry();
  }
}

BookPictureKey::BookPictureKey(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("pdfBookPrintPictureKey"));
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void BookPictureKey::set_guide(const BookAssemblyGuide& guide) {
  std::vector<BookShape> symbols = used_symbols(guide);
  if (symbols == symbols_) {
    return;
  }
  symbols_ = std::move(symbols);
  QStringList names;
  for (const BookShape symbol : symbols_) {
    names << symbol_text(symbol);
  }
  setAccessibleName(names.join(QStringLiteral(", ")));
  updateGeometry();
  update();
}

QSize BookPictureKey::sizeHint() const {
  return {static_cast<int>(std::ceil(flow_key(nullptr, symbols_, font(), 1.0, 0.0, 0.0, 0.0, {}))),
          std::max(18, static_cast<int>(std::ceil(QFontMetricsF(font()).height())))};
}

void BookPictureKey::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  BookPictureInks inks = theme_book_picture_inks();
  inks.ground = palette().color(QPalette::Window);
  flow_key(&painter, symbols_, font(), 1.0, 0.0, 0.0, height(), inks);
}

// --- Paper ---

BookStepsPage render_book_steps_page(const PdfBookPrintOptions& options, const BookAssemblyGuide& guide, double dpi) {
  const QSizeF sheet = book_sheet_points(options);
  const double per_point = dpi / 72.0;
  BookStepsPage page;
  page.image = QImage(QSize(std::max(1, static_cast<int>(std::lround(sheet.width() * per_point))),
                            std::max(1, static_cast<int>(std::lround(sheet.height() * per_point)))),
                      QImage::Format_RGB32);
  const CardInks inks = printed_card_inks();
  page.image.fill(inks.card);
  // Half an inch around, less on small paper.
  const double margin = std::min(36.0, sheet.height() * 0.06) * per_point;
  const double width = page.image.width() - 2.0 * margin;
  const double room = page.image.height() - 2.0 * margin;

  const std::vector<BookShape> symbols = used_symbols(guide);
  const QString heading = QObject::tr("Putting the book together");
  BookStepsType type;
  BookStepsLayout layout;
  double action_height = 0.0;
  double heading_height = 0.0;
  double top = 0.0;
  double key_width = 0.0;
  bool key_beside = true;
  // The largest letters with which everything fits, and with them the largest drawings.
  bool fits = false;
  for (double points = 11.0; !fits && points >= 5.0; points -= 0.25) {
    page.letters_points = points;
    const auto font_of = [&](double size, bool bold) {
      QFont font = QApplication::font();
      font.setPixelSize(std::max(1, static_cast<int>(std::lround(size * per_point))));
      font.setBold(bold);
      return font;
    };
    type.title = font_of(points, true);
    type.hint = font_of(points * 0.92, false);
    type.action = font_of(points * 1.35, true);
    type.unit = points * per_point / 13.0;
    key_width = flow_key(nullptr, symbols, type.hint, type.unit, 0.0, 0.0, 0.0, inks.picture);
    const double heading_width = QFontMetricsF(type.hint).horizontalAdvance(heading);
    key_beside = heading_width + key_width + 24.0 * type.unit <= width;
    heading_height = std::max(QFontMetricsF(type.hint).height(), 16.0 * type.unit);
    action_height = text_height(guide.action, type.action, width);
    top = heading_height * (key_beside ? 1.0 : 2.0) + 4.0 * type.unit + action_height + 9.0 * type.unit;
    for (int columns = 2; columns <= 6 && !fits; ++columns) {
      const double card = (width - kGap * type.unit * (columns - 1)) / columns;
      if (card < kLeastCardWidth * 0.86 * type.unit) {
        break;
      }
      layout = layout_book_steps(guide, type, width, columns);
      fits = top + layout.height <= room;
    }
  }

  QPainter painter(&page.image);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  painter.translate(margin, margin);
  if (!fits) {
    // Nothing is ever cut off: the whole page shrinks instead.
    const double shrink = room / (top + layout.height);
    painter.translate(width * (1.0 - shrink) / 2.0, 0.0);
    painter.scale(shrink, shrink);
    page.letters_points *= shrink;
  }
  flow_text(&painter, heading, type.hint, {0.0, 0.0}, width, inks.text);
  flow_key(&painter, symbols, type.hint, type.unit, width - key_width, key_beside ? 0.0 : heading_height,
           heading_height, inks.picture);
  flow_text(&painter, guide.action, type.action,
            {0.0, heading_height * (key_beside ? 1.0 : 2.0) + 4.0 * type.unit}, width, inks.text);
  painter.translate(0.0, top);
  for (std::size_t index = 0; index < guide.steps.size(); ++index) {
    paint_card(painter, guide.steps[index], static_cast<int>(index) + 1,
               book_picture_shapes(guide.steps[index].picture), layout.cards[index], type, inks);
  }
  if (!guide.tips.isEmpty()) {
    paint_card_frame(painter, layout.tips, inks, type.unit);
    paint_tips(painter, guide, layout.tips, type, inks);
  }
  painter.end();
  // Point sizes come out at their real size on paper.
  const int dots_per_meter = static_cast<int>(std::lround(dpi / 0.0254));
  page.image.setDotsPerMeterX(dots_per_meter);
  page.image.setDotsPerMeterY(dots_per_meter);
  return page;
}

}  // namespace patchy::ui
