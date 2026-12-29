#pragma once

#include "core/book_imposition.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <vector>

class QLabel;

namespace patchy::ui {

// The one thing the chosen style asks for, always in view in Print as Book beside the assembly
// steps, which scroll: fold or cut, which half goes where, and the edge the book is bound at
// (docs/pdf-book-print.md, "The main step"). Built only with Qt PDF.

struct BookActionPicture {
  BookPrintStyle style{BookPrintStyle::Booklet};
  bool right_to_left{false};
  // Sheet 1's first side, row by row: the number on each page, empty for a blank one.
  int columns{2};
  std::vector<QString> cells;
  int cover_cell{0};
  double sheet_aspect{1.4};  // width over height
  friend bool operator==(const BookActionPicture&, const BookActionPicture&) = default;
};

// Sheet 1 with its fold (dashed) or cut (solid), then what it becomes. The front cover is tinted
// in every stage.
class BookActionDiagram final : public QWidget {
public:
  explicit BookActionDiagram(QWidget* parent = nullptr);
  void set_picture(BookActionPicture picture);
  [[nodiscard]] const BookActionPicture& picture() const noexcept { return picture_; }
  [[nodiscard]] QSize sizeHint() const override;
  [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  BookActionPicture picture_;
};

class BookActionPanel final : public QWidget {
public:
  explicit BookActionPanel(QWidget* parent = nullptr);
  void set_action(const QString& title, const QStringList& details, BookActionPicture picture);

private:
  QLabel* title_{nullptr};
  BookActionDiagram* diagram_{nullptr};
  QLabel* details_{nullptr};
};

}  // namespace patchy::ui
