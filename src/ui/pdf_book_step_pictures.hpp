#pragma once

#include <QColor>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

#include <vector>

class QPainter;

namespace patchy::ui {

// The drawings of Print as Book's assembly steps (docs/pdf-book-print.md, "Picture steps").
// Patchy's own artwork, drawn in code. A step's facts (BookStepPicture, taken from the
// imposition the sheets print from) become a list of shapes, and the painter only paints that
// list, so a test can follow a drawing on model sheets without reading pixels.

enum class BookStepScene {
  PrintTwoSided,
  PrintOneSided,
  PrintFirstSides,
  ReloadStack,
  CheckSheet,
  StackSheets,
  StapleSheets,
  FoldSheets,
  TrimOpenEdge,
  SplitGroups,
  StackGroups,
  BindGroups,
  CutStack,
  JoinPiles,
  BindLeaves,
  CreaseZine,
  CutZine,
  CrossZine,
  FoldZine,
};

struct BookPictureCell {
  QString number;  // empty for a blank page
  bool upside_down{false};
  friend bool operator==(const BookPictureCell&, const BookPictureCell&) = default;
};

struct BookPictureSheet {
  int number{0};  // 0 = sheet 1
  // Row by row, as each side is seen; no back for a one-sided sheet.
  std::vector<BookPictureCell> front;
  std::vector<BookPictureCell> back;
  int cover_cell{-1};      // the front cover on the first side
  int first_page_cell{0};  // the page that comes first in the book on the first side
  friend bool operator==(const BookPictureSheet&, const BookPictureSheet&) = default;
};

struct BookStepPicture {
  BookStepScene scene{BookStepScene::PrintTwoSided};
  int columns{2};
  int rows{1};
  double sheet_aspect{1.4};  // width over height
  bool bound_right{false};   // the edge the finished book is held together at
  bool stapled{false};
  bool marks{true};  // the sheets print fold and cut marks
  int sheet_count{1};
  int group_count{1};
  // What the drawing shows of the stack or the groups: the first, the second and the last.
  std::vector<BookPictureSheet> sheets;
  std::vector<int> group_sheets;  // sheets in each group shown
  // By hand: how the stack goes back into the printer.
  bool last_sheet_first{false};
  bool same_edge_first{false};
  friend bool operator==(const BookStepPicture&, const BookStepPicture&) = default;
};

enum class BookShape {
  // A page of paper: `at` is its top left corner as the page is seen, `across` and `down` its
  // edges; `text` is its number.
  Page,
  Paper,       // paper without a page on it: the sheets under the first, a blank side
  Outline,     // the edge of a whole sheet
  Divide,      // the faint line between two pages of a sheet
  Fold,        // dash and dot: fold here
  Spine,       // an edge that is folded already
  Cut,         // bold dashes; scissors always stand at one end
  Scissors,    // at `at`, cutting along `across`
  PrintedCut,  // the solid cut mark the sheet itself carries
  Staple,
  BoundEdge,   // where the finished book is held together
  Stitch,
  Collation,   // the black block printed on a group's fold
  EdgeSign,    // the edge of the paper that goes into the printer first
  Move,        // an arrow: move or turn this
  Next,        // the small arrow to what it becomes
  Ghost,       // where something goes
  Tag,         // a sheet's number, beside the paper
  Dots,        // more of the same, left out
  Printer,
  Magnifier,
  Needle,
  Brush,
  NoFold,
};

struct BookPictureShape {
  BookShape shape{BookShape::Page};
  QPointF at;
  QPointF across;
  QPointF down;
  QPainterPath path;
  QString text;
  bool cover{false};
  bool upside_down{false};
  bool shaded{false};  // turned away from the viewer
  int sheet{-1};       // Page: the sheet and the cell it is, counted as in the imposition
  int cell{-1};
  bool back{false};
};

// Every drawing has this size, in units of its own.
[[nodiscard]] QSizeF book_picture_size();
[[nodiscard]] std::vector<BookPictureShape> book_picture_shapes(const BookStepPicture& picture);

struct BookPictureInks {
  QColor paper;
  QColor paper_shade;
  QColor ink;  // on paper
  QColor line;  // beside the paper
  QColor faint;
  QColor cover;
  QColor cover_text;
  QColor cut;
  QColor move;
  QColor ground;  // what the drawing stands on
};
[[nodiscard]] BookPictureInks theme_book_picture_inks();
// Black and gray on white, for the printed steps page.
[[nodiscard]] BookPictureInks printed_book_picture_inks();

// Paints the shapes to fit `target`, centred, keeping their proportions.
void paint_book_picture(QPainter& painter, const QRectF& target, const std::vector<BookPictureShape>& shapes,
                        const BookPictureInks& inks);
// One symbol alone, for the key: the cut with its scissors, the fold, or the cover's tint.
void paint_book_picture_symbol(QPainter& painter, const QRectF& target, BookShape shape, const BookPictureInks& inks);

}  // namespace patchy::ui
