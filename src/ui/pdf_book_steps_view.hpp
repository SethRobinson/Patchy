#pragma once

#include "ui/pdf_book_assembly.hpp"

#include <QFont>
#include <QImage>
#include <QRectF>
#include <QScrollArea>
#include <QSize>
#include <QString>
#include <QWidget>

#include <vector>

namespace patchy::ui {

// The assembly steps as numbered cards, a drawing with its action and a line or two each, for
// Print as Book's dialog and its printed steps page (docs/pdf-book-print.md, "Picture steps").
// Built only with Qt PDF.

// Letters and lengths of one place the cards are drawn in: the dialog or a page of paper.
struct BookStepsType {
  QFont action;
  QFont title;
  QFont hint;
  double unit{1.0};  // one pixel of the dialog
};

struct BookStepsLayout {
  struct Card {
    QRectF frame;
    QRectF badge;
    QRectF title;
    QRectF picture;
    QRectF hint;
  };
  int columns{1};
  std::vector<Card> cards;
  QRectF tips;  // empty without tips
  double height{0.0};
};
// The cards in rows of `columns`, `width` wide in all, each row as high as its fullest card.
[[nodiscard]] BookStepsLayout layout_book_steps(const BookAssemblyGuide& guide, const BookStepsType& type,
                                                double width, int columns);

class BookStepCard;

// The cards, scrolling when they need more room than there is.
class BookStepsView final : public QScrollArea {
public:
  explicit BookStepsView(QWidget* parent = nullptr);

  // Keeps the scroll position while the steps stay the same ones.
  void set_guide(BookAssemblyGuide guide);
  [[nodiscard]] const BookAssemblyGuide& guide() const noexcept { return guide_; }
  [[nodiscard]] const BookStepsLayout& cards_layout() const noexcept { return layout_; }
  [[nodiscard]] QSize sizeHint() const override;

protected:
  void resizeEvent(QResizeEvent* event) override;
  void changeEvent(QEvent* event) override;

private:
  friend class BookStepsContent;
  void fit_cards();
  void place_cards();
  [[nodiscard]] int height_for_width(int width) const;
  [[nodiscard]] int columns_for_width(int width) const;
  void limit_height();

  BookAssemblyGuide guide_;
  BookStepsLayout layout_;
  QWidget* content_{nullptr};
  std::vector<BookStepCard*> cards_;
  QWidget* tips_{nullptr};
};

// What the lines and the tint in the drawings mean: only those the guide uses.
class BookPictureKey final : public QWidget {
public:
  explicit BookPictureKey(QWidget* parent = nullptr);
  void set_guide(const BookAssemblyGuide& guide);
  [[nodiscard]] const std::vector<BookShape>& symbols() const noexcept { return symbols_; }
  [[nodiscard]] QSize sizeHint() const override;
  [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  std::vector<BookShape> symbols_;
};

// The steps as a page of their own, on a sheet of the book's paper: black on white, always one
// page, with the largest letters that fit.
struct BookStepsPage {
  QImage image;
  double letters_points{0.0};  // the size of the titles on paper
};
[[nodiscard]] BookStepsPage render_book_steps_page(const PdfBookPrintOptions& options,
                                                   const BookAssemblyGuide& guide, double dpi);

}  // namespace patchy::ui
