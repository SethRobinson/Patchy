// The picture steps of Print as Book (docs/pdf-book-print.md, "Picture steps"). The drawings are
// followed without reading a word: what their shapes show (which page lies where, where the
// scissors, the fold, the staples and the bound edge are) is done to model sheets that carry
// Patchy's printed sides, and the finished book is read back page by page.

#include "test_harness.hpp"
#include "ui_test_groups.hpp"

#if defined(PATCHY_HAVE_QT_PDF)

#include "book_paper_model.hpp"
#include "core/book_imposition.hpp"
#include "pdf_book_paper_test_support.hpp"
#include "pdf_viewer_test_support.hpp"
#include "spin_button_checks.hpp"
#include "ui/localization.hpp"
#include "ui/pdf_book_assembly.hpp"
#include "ui/pdf_book_print_dialog.hpp"
#include "ui/pdf_book_step_pictures.hpp"
#include "ui/pdf_book_steps_view.hpp"
#include "ui_test_support.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFontMetricsF>
#include <QImage>
#include <QLabel>
#include <QPdfDocument>
#include <QRegularExpression>
#include <QScrollBar>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace paper = patchy::test::paper;

using patchy::BookPrintStyle;
using patchy::test::ui::book_paper_support::face_from;
using patchy::test::ui::book_paper_support::mark_pdf_bytes;
using patchy::test::ui::book_paper_support::promise_for;
using patchy::test::ui::book_paper_support::single_pages;
using patchy::test::ui::book_paper_support::write_pdf;
using patchy::test::ui::pdf_viewer_support::BookDialog;
using patchy::test::ui::pdf_viewer_support::with_book_dialog;
using patchy::ui::BookAssemblyGuide;
using patchy::ui::BookAssemblyStep;
using patchy::ui::BookPictureShape;
using patchy::ui::BookShape;
using patchy::ui::BookStepScene;
using patchy::ui::PdfBookPrintOptions;

const std::vector<BookPrintStyle> kStyles{BookPrintStyle::Booklet, BookPrintStyle::Signatures,
                                          BookPrintStyle::CutAndStack, BookPrintStyle::MiniZine};

void require(bool holds, const std::string& what) {
  if (!holds) {
    throw std::runtime_error(what);
  }
}

// One drawing, looked at.
class Drawing {
public:
  explicit Drawing(const BookAssemblyStep& step)
      : scene_(step.picture.scene), shapes_(patchy::ui::book_picture_shapes(step.picture)) {
    const QSizeF size = patchy::ui::book_picture_size();
    const QRectF canvas(-0.5, -0.5, size.width() + 1.0, size.height() + 1.0);
    for (const BookPictureShape& shape : shapes_) {
      const bool page = shape.shape == BookShape::Page || shape.shape == BookShape::Paper;
      const QRectF bounds =
          page ? QPolygonF({shape.at, shape.at + shape.across, shape.at + shape.down, shape.at + shape.across + shape.down})
                     .boundingRect()
               : shape.path.controlPointRect();
      // By corners: an upright line has no width, and QRectF counts that as nothing to contain.
      require(canvas.contains(bounds.topLeft()) && canvas.contains(bounds.bottomRight()),
              QStringLiteral("shape %1 of scene %2 leaves the drawing: %3, %4 to %5, %6")
                  .arg(static_cast<int>(shape.shape))
                  .arg(static_cast<int>(scene_))
                  .arg(bounds.left())
                  .arg(bounds.top())
                  .arg(bounds.right())
                  .arg(bounds.bottom())
                  .toStdString());
    }
  }

  [[nodiscard]] BookStepScene scene() const { return scene_; }
  [[nodiscard]] std::vector<const BookPictureShape*> all(BookShape kind) const {
    std::vector<const BookPictureShape*> found;
    for (const BookPictureShape& shape : shapes_) {
      if (shape.shape == kind) {
        found.push_back(&shape);
      }
    }
    return found;
  }
  [[nodiscard]] const BookPictureShape& one(BookShape kind) const {
    const auto found = all(kind);
    require(found.size() == 1U, "a drawing shows a symbol more or less than once");
    return *found.front();
  }
  [[nodiscard]] std::vector<const BookPictureShape*> pages() const { return all(BookShape::Page); }

private:
  BookStepScene scene_;
  std::vector<BookPictureShape> shapes_;
};

QPointF centre(const BookPictureShape& page) { return page.at + page.across / 2.0 + page.down / 2.0; }
double left(const BookPictureShape& page) { return std::min(page.at.x(), page.at.x() + page.across.x()); }
double right(const BookPictureShape& page) { return std::max(page.at.x(), page.at.x() + page.across.x()); }
QPointF start(const BookPictureShape& line) { return line.path.pointAtPercent(0.0); }
QPointF end(const BookPictureShape& line) { return line.path.pointAtPercent(1.0); }
// A script written without spaces breaks between any two letters.
bool breaks_anywhere(const QString& word) {
  return std::any_of(word.begin(), word.end(), [](QChar letter) {
    const auto script = letter.script();
    return script == QChar::Script_Han || script == QChar::Script_Hiragana || script == QChar::Script_Katakana;
  });
}
bool near(double a, double b, double tolerance = 0.6) { return std::abs(a - b) <= tolerance; }

QString number_on(const paper::Face& face) {
  const paper::PageReading page = paper::read_page(face);
  require(page.kind != paper::PageReading::Kind::Unreadable, "a page cannot be read");
  return page.kind == paper::PageReading::Kind::Blank ? QString() : QString::number(page.number);
}

// Every page drawn from the sheets is the page on the paper there, the same way up unless the
// drawing shows it standing, and the cover's tint is on page 1 and nowhere else.
void check_pages(const Drawing& drawing, const paper::Stack& sheets, int columns, int rows) {
  const bool upright = drawing.scene() == BookStepScene::CrossZine || drawing.scene() == BookStepScene::FoldZine;
  for (const BookPictureShape* shape : drawing.pages()) {
    const paper::Piece& sheet = sheets.at(static_cast<std::size_t>(shape->sheet));
    const paper::Face& face = shape->back ? sheet.down : sheet.up;
    const int width = face.width / columns;
    const int height = face.height / rows;
    const paper::PageReading page = paper::read_page(
        paper::part(face, shape->cell % columns * (face.width - width) / std::max(1, columns - 1),
                    shape->cell / columns * height, width, height));
    const QString number = page.kind == paper::PageReading::Kind::Blank ? QString() : QString::number(page.number);
    require(shape->text == number, "a drawing shows page '" + shape->text.toStdString() + "' where the sheet has '" +
                                       number.toStdString() + "'");
    require(upright || number.isEmpty() ||
                shape->upside_down == (page.kind == paper::PageReading::Kind::UpsideDown),
            "a page is drawn the wrong way up");
    require(shape->cover == (number == QStringLiteral("1")), "the cover's tint is on the wrong page");
  }
}

// The edge of `page` that `line` runs along.
paper::Edge edge_at(const BookPictureShape& page, const BookPictureShape& line) {
  const double x = start(line).x();
  const bool at_left = near(x, left(page));
  require(at_left != near(x, right(page)), "a line is not on one edge of the page");
  return at_left ? paper::Edge::Left : paper::Edge::Right;
}

// The finished book beside a folding step: the page on its front and the edge it is folded at.
struct Finished {
  QString front;
  paper::Edge spine{paper::Edge::Left};
};
Finished finished_book(const Drawing& drawing) {
  const BookPictureShape& page = *drawing.pages().back();
  const auto spines = drawing.all(BookShape::Spine);
  require(!spines.empty(), "the finished book shows no folded edge");
  return {page.text, edge_at(page, *spines.back())};
}

// A stack folded as drawn: the page beside the fold that stays in front is up, the fold on the
// side of it that the drawing shows.
paper::Book folded_as_drawn(const Drawing& drawing, const paper::Stack& stack) {
  const double fold = start(drawing.one(BookShape::Fold)).x();
  const BookPictureShape* front = nullptr;
  for (const BookPictureShape* page : drawing.pages()) {
    if (!page->shaded && front == nullptr) {
      front = page;
    }
  }
  require(front != nullptr, "no page stays in front");
  const paper::Edge spine = near(left(*front), fold) ? paper::Edge::Left : paper::Edge::Right;
  require(spine == paper::Edge::Left || near(right(*front), fold), "the front page does not touch the fold");
  // The other half goes round behind: its arrow passes behind the paper from one side to the
  // other, painted before any of it.
  const BookPictureShape& arrow = drawing.one(BookShape::Move);
  require((start(arrow).x() < fold) == (spine == paper::Edge::Left) &&
              (end(arrow).x() < fold) != (spine == paper::Edge::Left),
          "the arrow does not carry the other half over");
  const Finished finished = finished_book(drawing);
  require(finished.front == front->text && finished.spine == spine, "the finished book is not the one being folded");
  paper::Book book = paper::folded_in_half(stack);
  if (book.spine != spine) {
    book = paper::turned_over(book);
  }
  require(number_on(book.leaves.front().up) == front->text, "folded as drawn, another page is in front");
  return book;
}

// Follows the drawings from the printed sheets to the books.
class Reader {
public:
  Reader(const BookAssemblyGuide& guide, paper::Stack sheets, int columns, int rows)
      : sheets_(std::move(sheets)), columns_(columns), rows_(rows) {
    for (const BookAssemblyStep& step : guide.steps) {
      const Drawing drawing(step);
      check_pages(drawing, sheets_, columns_, rows_);
      follow(drawing, step);
      scenes_.push_back(drawing.scene());
    }
  }

  [[nodiscard]] const std::vector<paper::Book>& books() const { return books_; }
  [[nodiscard]] bool saw(BookStepScene scene) const {
    return std::find(scenes_.begin(), scenes_.end(), scene) != scenes_.end();
  }

private:
  void follow(const Drawing& drawing, const BookAssemblyStep& step) {
    switch (drawing.scene()) {
      case BookStepScene::PrintTwoSided:
      case BookStepScene::PrintOneSided:
      case BookStepScene::PrintFirstSides:
      case BookStepScene::ReloadStack:
        break;
      case BookStepScene::CheckSheet: {
        // First side on the left, second side on the right, the arrow from one to the other.
        double first_right = 0.0;
        double second_left = 1000.0;
        for (const BookPictureShape* page : drawing.pages()) {
          page->back ? second_left = std::min(second_left, left(*page))
                     : first_right = std::max(first_right, right(*page));
        }
        require(first_right < second_left && start(drawing.one(BookShape::Move)).x() < first_right &&
                    end(drawing.one(BookShape::Move)).x() > second_left,
                "the check does not turn sheet 1 over");
        break;
      }
      case BookStepScene::StackSheets:
        require(sheets_from_the_top(drawing).front() == 0, "sheet 1 is not on top");
        break;
      case BookStepScene::StapleSheets: {
        const double fold = start(drawing.one(BookShape::Fold)).x();
        require(near(fold, right(*drawing.pages()[0])) && near(fold, left(*drawing.pages()[1])),
                "the centre line is not between the two pages");
        const auto staples = drawing.all(BookShape::Staple);
        require(staples.size() == 2U, "two staples");
        for (const BookPictureShape* staple : staples) {
          require(near(start(*staple).x(), fold) && near(end(*staple).x(), fold), "a staple is off the centre line");
        }
        break;
      }
      case BookStepScene::FoldSheets:
        fold(drawing, step);
        break;
      case BookStepScene::TrimOpenEdge: {
        const Finished finished = finished_book(drawing);
        const double cut = start(drawing.one(BookShape::Cut)).x();
        const double middle = centre(*drawing.pages().back()).x();
        require((cut > middle) == (finished.spine == paper::Edge::Left), "the trim is not at the open edge");
        check_scissors(drawing);
        require(!books_.empty() && books_.back().spine == finished.spine &&
                    number_on(books_.back().leaves.front().up) == finished.front,
                "the trimmed book is another one");
        break;
      }
      case BookStepScene::SplitGroups:
        split(drawing, step);
        break;
      case BookStepScene::StackGroups:
        stack_groups(drawing);
        break;
      case BookStepScene::BindGroups: {
        const BookPictureShape& cover = *drawing.pages().back();
        const bool spine_left = std::abs(start(*drawing.all(BookShape::Stitch).front()).x() - left(cover)) <
                                std::abs(start(*drawing.all(BookShape::Stitch).front()).x() - right(cover));
        for (const BookPictureShape* stitch : drawing.all(BookShape::Stitch)) {
          for (const QPointF point : {start(*stitch), end(*stitch)}) {
            require(spine_left ? point.x() < left(cover) + 0.6 : point.x() > right(cover) - 0.6,
                    "the thread is not at the folds");
          }
        }
        require(!books_.empty() && (books_.back().spine == paper::Edge::Left) == spine_left &&
                    number_on(books_.back().leaves.front().up) == cover.text,
                "the book being sewn is another one");
        break;
      }
      case BookStepScene::CutStack: {
        const auto pages = drawing.pages();
        const BookPictureShape& cut = drawing.one(BookShape::Cut);
        require(pages.size() == 2U && near(start(cut).x(), end(cut).x()) && near(start(cut).x(), right(*pages[0])) &&
                    near(start(cut).x(), left(*pages[1])),
                "the cut is not between the two pages");
        double top = std::min(start(cut).y(), end(cut).y());
        double bottom = std::max(start(cut).y(), end(cut).y());
        for (const BookPictureShape* mark : drawing.all(BookShape::PrintedCut)) {
          require(near(start(*mark).x(), start(cut).x()), "a printed mark is off the cut");
          top = std::min(top, start(*mark).y());
          bottom = std::max(bottom, end(*mark).y());
        }
        require(near(top, pages[0]->at.y()) && near(bottom, pages[0]->at.y() + pages[0]->down.y()),
                "the cut does not run from edge to edge");
        check_scissors(drawing);
        require(drawing.all(BookShape::NoFold).size() == 1U && drawing.all(BookShape::Fold).empty(),
                "nothing says not to fold");
        piles_ = paper::cut_in_half(sheets_);
        break;
      }
      case BookStepScene::JoinPiles: {
        const auto pages = drawing.pages();
        require(pages.size() == 2U, "two piles");
        const BookPictureShape* stays = pages[0];
        const BookPictureShape* moves = pages[1];
        const BookPictureShape& arrow = drawing.one(BookShape::Move);
        const QRectF ghost = drawing.one(BookShape::Ghost).path.boundingRect();
        require(QLineF(start(arrow), centre(*moves)).length() < QLineF(start(arrow), centre(*stays)).length() &&
                    ghost.contains(end(arrow)),
                "the arrow does not carry the second pile to its place");
        require(near(ghost.left(), left(*stays) + stays->down.x()) && ghost.top() > stays->at.y() + stays->down.y(),
                "the second pile's place is not under the first");
        const auto pile = [this](const BookPictureShape& page) -> const paper::Stack& {
          return number_on(piles_.first.front().up) == page.text ? piles_.first : piles_.second;
        };
        require(&pile(*stays) != &pile(*moves), "the piles are not the two that were cut");
        leaves_ = paper::put_under(pile(*stays), pile(*moves));
        break;
      }
      case BookStepScene::BindLeaves: {
        const BookPictureShape& page = drawing.one(BookShape::Page);
        require(number_on(leaves_.front().up) == page.text, "the book being bound is another one");
        books_.push_back({leaves_, edge_at(page, drawing.one(BookShape::BoundEdge))});
        break;
      }
      case BookStepScene::CreaseZine: {
        std::vector<double> upright;
        for (const BookPictureShape* line : drawing.all(BookShape::Fold)) {
          if (near(start(*line).x(), end(*line).x())) {
            upright.push_back(start(*line).x());
          } else {
            require(near(start(*line).y(), drawing.pages()[static_cast<std::size_t>(columns_)]->at.y()),
                    "the long crease is not between the rows");
          }
        }
        require(static_cast<int>(upright.size()) == columns_ - 1, "a crease is missing");
        for (int column = 1; column < columns_; ++column) {
          require(near(upright[static_cast<std::size_t>(column - 1)],
                       left(*drawing.pages()[static_cast<std::size_t>(column)])),
                  "a crease is not between two pages");
        }
        break;
      }
      case BookStepScene::CutZine:
        cut_zine(drawing);
        break;
      case BookStepScene::CrossZine: {
        const paper::ZineCross cross = paper::zine_cross(sheets_.front());
        auto pages = drawing.pages();
        std::sort(pages.begin(), pages.end(), [](const auto* a, const auto* b) { return left(*a) < left(*b); });
        require(pages.size() == 4U, "the standing strip has four panels");
        const QStringList standing{number_on(cross.openings[0].left), number_on(cross.openings[0].right),
                                   number_on(cross.openings[1].left), number_on(cross.openings[1].right)};
        for (int panel = 0; panel < 4; ++panel) {
          require(pages[static_cast<std::size_t>(panel)]->text == standing[panel],
                  "the standing strip shows another side");
        }
        // Both ends are pushed toward the middle.
        const auto arrows = drawing.all(BookShape::Move);
        require(arrows.size() == 2U && start(*arrows[0]).x() < end(*arrows[0]).x() &&
                    end(*arrows[0]).x() < end(*arrows[1]).x() && end(*arrows[1]).x() < start(*arrows[1]).x(),
                "the ends are not pushed together");
        break;
      }
      case BookStepScene::FoldZine:
        fold_zine(drawing);
        break;
    }
  }

  // The scissors stand at an end of the cut and point along it.
  static void check_scissors(const Drawing& drawing) {
    const BookPictureShape& cut = drawing.one(BookShape::Cut);
    const BookPictureShape& scissors = drawing.one(BookShape::Scissors);
    const QPointF along = end(cut) - start(cut);
    const double length = std::hypot(along.x(), along.y());
    const double aim = QPointF::dotProduct(scissors.across, along) /
                       (length * std::hypot(scissors.across.x(), scissors.across.y()));
    require(aim > 0.99, "the scissors do not point along the cut");
    require(QLineF(scissors.at, start(cut)).length() < 15.0, "the scissors are not at the cut");
  }

  // The sheets a drawing lists from the top of the pile down, numbered as printed.
  static std::vector<int> sheets_from_the_top(const Drawing& drawing) {
    std::vector<std::pair<double, int>> listed;
    for (const BookPictureShape* page : drawing.pages()) {
      if (listed.empty() || listed.back().second != page->sheet || !near(listed.back().first, page->at.y())) {
        listed.emplace_back(page->at.y(), page->sheet);
      }
    }
    std::sort(listed.begin(), listed.end());
    std::vector<int> order;
    for (const auto& [y, sheet] : listed) {
      require(order.empty() || sheet > order.back(), "the sheets are drawn out of order");
      order.push_back(sheet);
    }
    require(end(drawing.one(BookShape::Move)).y() > start(drawing.one(BookShape::Move)).y(),
            "the order does not run downward");
    return order;
  }

  void split(const Drawing& drawing, const BookAssemblyStep& step) {
    // Left of the arrow the whole stack, right of it the groups, top sheet up.
    const double arrow = start(drawing.one(BookShape::Next)).x();
    std::vector<std::pair<double, int>> tops;
    for (const BookPictureShape* page : drawing.pages()) {
      if (left(*page) > arrow && (tops.empty() || tops.back().second != page->sheet)) {
        tops.emplace_back(page->at.y(), page->sheet);
      }
    }
    std::sort(tops.begin(), tops.end());
    require(tops.size() == step.picture.group_sheets.size() && tops.front().second == 0, "the first group is not on top");
    // The groups shown are the first, the second and the last; the second says how many sheets a
    // group has.
    const int per_group = tops[1].second;
    for (int first = 0; first < static_cast<int>(sheets_.size()); first += per_group) {
      const int last = std::min(static_cast<int>(sheets_.size()), first + per_group);
      groups_.emplace_back(sheets_.begin() + first, sheets_.begin() + last);
    }
    require(static_cast<int>(groups_.size()) == step.picture.group_count, "the drawing counts other groups");
    require(tops.back().second == static_cast<int>(sheets_.size() - groups_.back().size()),
            "the last group starts elsewhere");
  }

  void fold(const Drawing& drawing, const BookAssemblyStep& step) {
    if (groups_.empty()) {
      books_.push_back(folded_as_drawn(drawing, sheets_));
      require(step.picture.stapled == (drawing.all(BookShape::Staple).size() == 4U), "the staples got lost");
      return;
    }
    folded_groups_.push_back(folded_as_drawn(drawing, groups_.front()));
  }

  void stack_groups(const Drawing& drawing) {
    // The pile: each group lies with its fold where the drawing has it, its first page up.
    const double arrow = start(drawing.one(BookShape::Next)).x();
    const auto spines = drawing.all(BookShape::Spine);
    std::vector<std::pair<double, const BookPictureShape*>> pile;
    for (const BookPictureShape* page : drawing.pages()) {
      if (right(*page) < arrow) {
        pile.emplace_back(page->at.y(), page);
      }
    }
    std::sort(pile.begin(), pile.end());
    require(pile.size() == spines.size() && pile.front().second->text == QStringLiteral("1"), "the first group is not on top");
    const paper::Edge spine = near(start(*spines.front()).x(), pile.back().second->at.x())
                                  ? paper::Edge::Left
                                  : paper::Edge::Right;
    paper::Book book;
    book.spine = spine;
    std::vector<QString> fronts;
    for (const paper::Stack& group : groups_) {
      paper::Book folded = paper::folded_in_half(group);
      if (folded.spine != spine) {
        folded = paper::turned_over(folded);
      }
      fronts.push_back(number_on(folded.leaves.front().up));
      book.leaves.insert(book.leaves.end(), folded.leaves.begin(), folded.leaves.end());
    }
    require(pile[0].second->text == fronts.front() && pile[1].second->text == fronts[1] &&
                pile.back().second->text == fronts.back(),
            "a group lies with another page up");
    books_.push_back(std::move(book));
    // The standing book: the cover's own fold side, and a staircase of marks from the second
    // group on, each lower on its fold than the last.
    const BookPictureShape& cover = *drawing.pages().back();
    require(cover.text == QStringLiteral("1"), "the standing book shows another page");
    std::vector<const BookPictureShape*> strips;
    for (const BookPictureShape* strip : drawing.all(BookShape::Paper)) {
      if (left(*strip) > arrow) {
        strips.push_back(strip);
      }
    }
    require(strips.size() == std::min<std::size_t>(groups_.size(), 5U), "the standing book has other groups");
    std::sort(strips.begin(), strips.end(), [](const auto* a, const auto* b) { return a->sheet < b->sheet; });
    for (std::size_t group = 1; group < strips.size(); ++group) {
      require((left(*strips[group]) < left(*strips[group - 1])) == (spine == paper::Edge::Left),
              "the groups stand in another order");
    }
    double last = -1.0;
    std::size_t marked = 0;
    for (const BookPictureShape* mark : drawing.all(BookShape::Collation)) {
      // Drawn from the far end; find its strip and how far down that strip it is.
      const QRectF bounds = mark->path.boundingRect();
      for (const BookPictureShape* strip : strips) {
        if (near(bounds.left(), left(*strip)) && near(bounds.right(), right(*strip))) {
          require(strip->sheet > 0, "the first group has no mark");
          const double depth = mark->path.elementAt(0).y - strip->at.y();
          require(last < 0.0 || depth < last, "the marks do not step down");
          last = depth;
          ++marked;
        }
      }
    }
    require(marked == 0U || marked == strips.size() - 1U, "a mark is missing");
  }

  void cut_zine(const Drawing& drawing) {
    check_scissors(drawing);
    // The folded sheet: two panels side by side, its folded edge, and the cut from there to the
    // crease between the panels, where the two rows meet.
    const double arrow = start(drawing.one(BookShape::Next)).x();
    const BookPictureShape& cut = drawing.one(BookShape::Cut);
    const BookPictureShape& edge = drawing.one(BookShape::Spine);
    require(near(start(cut).x(), start(edge).x()), "the cut does not start at the fold");
    std::vector<const BookPictureShape*> folded;
    for (const BookPictureShape* page : drawing.pages()) {
      if (left(*page) > arrow) {
        folded.push_back(page);
      }
    }
    require(folded.size() == 4U, "the folded sheet shows four panels");
    const BookPictureShape& beside_fold = near(left(*folded[0]), start(edge).x()) ? *folded[0] : *folded[1];
    require(near(end(cut).x(), left(beside_fold)) || near(end(cut).x(), right(beside_fold)),
            "the cut does not end at the first crease");
    require(near(start(cut).y(), folded[2]->at.y()) && near(end(cut).y(), folded[2]->at.y()),
            "the cut is not between the rows");
    // Opened out it is the line on the sheet: the two middle panels.
    require(beside_fold.cell == 1 || beside_fold.cell == 2, "the cut is not in the middle panels");
  }

  void fold_zine(const Drawing& drawing) {
    const Finished finished = finished_book(drawing);
    const auto pages = drawing.pages();
    // The flaps of the cross, the finished book last. The flap with the cover and the one that
    // turns its back cover to it stand side by side at the front.
    require(pages.size() == 5U, "four flaps and the finished book");
    for (const paper::Piece& sheet : sheets_) {
      const paper::ZineCross cross = paper::zine_cross(sheet);
      bool found = false;
      for (std::size_t outside = 0; outside < cross.openings.size() && !found; ++outside) {
        paper::Book book = paper::folded_zine(cross, outside);
        if (book.spine != finished.spine) {
          book = paper::turned_over(book);
        }
        const auto covers = std::make_pair(number_on(book.leaves.front().up), number_on(book.leaves.back().down));
        if (&sheet == &sheets_.front()) {
          found = covers.first == finished.front;
          if (found) {
            require(pages[2]->text == covers.first && pages[3]->text == covers.second,
                    "the flaps at the front are not the covers");
          }
          outside_ = outside;
        } else {
          found = outside == outside_;  // every sheet folds the same way
        }
        if (found) {
          books_.push_back(std::move(book));
        }
      }
      require(found, "folded as drawn, the cover is not outside");
    }
  }

  paper::Stack sheets_;
  int columns_;
  int rows_;
  std::vector<BookStepScene> scenes_;
  std::vector<paper::Stack> groups_;
  std::vector<paper::Book> folded_groups_;
  std::pair<paper::Stack, paper::Stack> piles_;
  paper::Stack leaves_;
  std::size_t outside_{0};
  std::vector<paper::Book> books_;
};

// What the reload drawing shows: which sheet lies nearest the printer, and at which end of the
// paper the marked edge is.
struct Reloaded {
  bool last_sheet_first{false};
  bool same_edge_first{false};
};
Reloaded reload_as_drawn(const BookAssemblyStep& first_pass, const BookAssemblyStep& reload, int sheets) {
  // The first pass marks the edge that leads the paper out, which is the one that went in first.
  const Drawing printed(first_pass);
  const auto papers = printed.pages();
  const BookPictureShape& mark = printed.one(BookShape::EdgeSign);
  require(start(mark).y() > centre(*papers.front()).y() &&
              end(printed.one(BookShape::Printer)).isNull(),
          "the edge that goes in first is not marked");
  const Drawing drawing(reload);
  auto tags = drawing.all(BookShape::Tag);
  auto edges = drawing.all(BookShape::EdgeSign);
  const auto stacked = drawing.all(BookShape::Paper);
  require(!tags.empty() && tags.size() == edges.size() && tags.size() == stacked.size(), "a sheet has no number or edge");
  // The printer is below; nearest means lowest.
  std::sort(tags.begin(), tags.end(), [](const auto* a, const auto* b) { return a->at.y() > b->at.y(); });
  const double printer = drawing.one(BookShape::Printer).at.y();
  Reloaded shown;
  shown.last_sheet_first = tags.front()->text != QStringLiteral("1");
  require(tags.front()->text == (shown.last_sheet_first ? QString::number(sheets) : QStringLiteral("1")),
          "another sheet lies nearest the printer");
  for (std::size_t index = 0; index < stacked.size(); ++index) {
    const double middle = centre(*stacked[index]).y();
    const bool toward_printer = start(*edges[index]).y() > middle;
    require(index == 0 || toward_printer == shown.same_edge_first, "the sheets lie different ways round");
    shown.same_edge_first = toward_printer;
    require(stacked[index]->at.y() < printer, "a sheet is not above the printer");
  }
  return shown;
}

std::string describe(const PdfBookPrintOptions& options, int pages) {
  const char* names[] = {"booklet", "sewn book", "cut and stack", "zine"};
  return std::string(names[static_cast<int>(options.style)]) + ", " + std::to_string(pages) + " pages" +
         (options.right_to_left ? ", right to left" : "") + (options.manual_duplex ? ", by hand" : "") +
         (options.reverse_backs ? ", last sheet first" : "") + (options.turn_backs ? ", backs turned" : "") +
         (options.marks ? "" : ", no marks");
}

// Every style, both reading directions, automatic and by hand, a stack of one sheet and of many:
// the pictures alone, without a word, end in the right book.
void ui_pdf_book_print_pictures_make_real_books() {
  int followed = 0;
  for (const int count : {4, 9, 23}) {
    QPdfDocument document;
    CHECK(document.load(write_pdf(QStringLiteral("ui_pdf_book_pictures.pdf"), mark_pdf_bytes(single_pages(count)))) ==
          QPdfDocument::Error::None);
    const auto sizes = patchy::ui::book_pdf_page_sizes(document);
    for (const BookPrintStyle style : kStyles) {
      for (int choice = 0; choice < 10; ++choice) {
        PdfBookPrintOptions options;
        options.style = style;
        options.sheets_per_signature = 2;
        options.paper = QPageSize::A4;
        options.spine_margin_mm = 6.0;  // so no page touches the cell beside it
        options.right_to_left = (choice & 1) != 0;
        options.manual_duplex = choice >= 2;
        options.turn_backs = choice >= 6;
        options.reverse_backs = options.manual_duplex && (choice & 2) != 0;
        options.marks = choice != 1;
        if (style == BookPrintStyle::MiniZine && options.manual_duplex) {
          continue;
        }
        const auto pages = patchy::ui::book_source_pages(options, sizes);
        const auto imposition = patchy::ui::book_imposition_for(options, pages);
        const auto guide = patchy::ui::book_assembly_guide(options, imposition, pages);
        const std::string name = describe(options, count) + ": ";
        std::vector<paper::Face> fronts;
        std::vector<paper::Face> backs;
        const int sheets = static_cast<int>(imposition.sheets.size());
        for (int sheet = 0; sheet < sheets; ++sheet) {
          for (int back = 0; back < (imposition.two_sided ? 2 : 1); ++back) {
            (back != 0 ? backs : fronts)
                .push_back(face_from(patchy::ui::render_book_sheet_side(document, options, imposition, pages, sheet,
                                                                        back != 0, 72.0)));
          }
        }
        try {
          std::vector<paper::Stack> printed;
          if (!imposition.two_sided) {
            printed.push_back(paper::print_one_sided(fronts));
          } else if (!options.manual_duplex) {
            std::vector<paper::Face> sides;
            for (int sheet = 0; sheet < sheets; ++sheet) {
              sides.push_back(fronts[static_cast<std::size_t>(sheet)]);
              sides.push_back(backs[static_cast<std::size_t>(sheet)]);
            }
            printed.push_back(paper::print_two_sided(sides, paper::Flip::ShortEdge));
          } else {
            const Reloaded shown = reload_as_drawn(guide.steps[0], guide.steps[1], sheets);
            require(sheets == 1 || shown.last_sheet_first == options.reverse_backs, "the stack is drawn upside down");
            if (options.reverse_backs) {
              std::reverse(backs.begin(), backs.end());  // Patchy sends them so
            }
            for (int kind = 0; kind < 8; ++kind) {
              const paper::HandPrinter printer{(kind & 1) != 0, (kind & 2) != 0, (kind & 4) != 0};
              auto by_hand = paper::print_by_hand(
                  printer, fronts, shown.same_edge_first ? paper::Reload::SameEdgeFirst : paper::Reload::OtherEdgeFirst,
                  [&backs](bool) { return backs; });
              if (sheets == 1 || by_hand.last_sheet_went_first == shown.last_sheet_first) {
                printed.push_back(std::move(by_hand.sheets));
              }
            }
            require(printed.size() == (sheets == 1 ? 8U : 4U), "no printer takes the stack as drawn");
          }
          for (const paper::Stack& stack : printed) {
            const Reader reader(guide, stack, imposition.columns, imposition.rows);
            const std::string wrong = paper::complaint(reader.books(), promise_for(options, count),
                                                       style == BookPrintStyle::MiniZine ? 8 : 4);
            require(wrong.empty(), wrong);
            ++followed;
          }
        } catch (const std::runtime_error& error) {
          throw std::runtime_error(name + error.what());
        }
      }
    }
  }
  std::printf("[INFO] %d books made from the pictures\n", followed);
}

// The parts of the dialog's steps area.
struct StepsArea {
  QLabel* summary{nullptr};
  QLabel* action{nullptr};
  patchy::ui::BookPictureKey* key{nullptr};
  QComboBox* direction{nullptr};
  QComboBox* two_sided{nullptr};
  [[nodiscard]] bool complete() const {
    return summary != nullptr && action != nullptr && key != nullptr && direction != nullptr && two_sided != nullptr;
  }
};
StepsArea steps_area(QDialog& dialog) {
  StepsArea area;
  area.summary = dialog.findChild<QLabel*>(QStringLiteral("pdfBookPrintSummaryLabel"));
  area.action = dialog.findChild<QLabel*>(QStringLiteral("pdfBookPrintActionTitle"));
  area.key = dynamic_cast<patchy::ui::BookPictureKey*>(
      dialog.findChild<QWidget*>(QStringLiteral("pdfBookPrintPictureKey")));
  area.direction = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintDirectionCombo"));
  area.two_sided = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintTwoSidedCombo"));
  CHECK(area.complete());
  return area;
}

bool wait_for_previews(const BookDialog& parts) {
  return patchy::test::ui::process_events_until(
      [&parts] {
        return parts.front->property("bookPreviewReady").toBool() &&
               (!parts.back->isVisible() || parts.back->property("bookPreviewReady").toBool());
      },
      20000);
}

bool shown_whole(const QWidget& part) {
  return part.isVisible() && part.visibleRegion().boundingRect() == part.rect() &&
         (!part.hasHeightForWidth() || part.height() >= part.heightForWidth(part.width()));
}

// Fold or cut, said where nobody can miss it: the style's name, the summary, the main step over
// the cards, which stays in view while they scroll, and the scissors in the cards themselves.
void ui_pdf_book_print_says_fold_or_cut() {
  struct Style {
    const char* token;
    const char* name;
    const char* summary;
    const char* action;
    BookStepScene main_step;
    std::vector<BookShape> key;
  };
  with_book_dialog(
      QStringLiteral("ui_pdf_book_pictures.pdf"), mark_pdf_bytes(single_pages(9)), QStringLiteral("booklet"),
      [](QDialog& dialog, const BookDialog& parts) {
        const StepsArea area = steps_area(dialog);
        if (!area.complete()) {
          return;
        }
        CHECK(area.direction->itemText(1).contains(QStringLiteral("manga")));
        for (const Style& style :
             {Style{"booklet", "Fold and staple", "Folded, not cut.", "Fold the whole stack in half. Do not cut it.",
                    BookStepScene::FoldSheets, {BookShape::Cut, BookShape::Fold, BookShape::Page}},
              Style{"signatures", "Fold in groups", "Folded, not cut.", "Fold each group of sheets in half.",
                    BookStepScene::FoldSheets, {BookShape::Cut, BookShape::Fold, BookShape::Page}},
              Style{"cut-stack", "Cut in half and stack (no folding)", "Cut, not folded.",
                    "Cut the stack in half. Do not fold it.", BookStepScene::CutStack,
                    {BookShape::Cut, BookShape::Page}},
              Style{"zine", "Fold and cut", "Folded, with one cut.", "Fold each sheet into eight panels",
                    BookStepScene::CutZine, {BookShape::Cut, BookShape::Fold, BookShape::Page}}}) {
          for (const bool right_to_left : {false, true}) {
            area.direction->setCurrentIndex(right_to_left ? 1 : 0);
            parts.style->setCurrentIndex(parts.style->findData(QLatin1String(style.token)));
            QApplication::processEvents();
            CHECK(parts.style->currentText().startsWith(QLatin1String(style.name)));
            CHECK(!parts.style->currentText().contains(QStringLiteral("staple")) ||
                  QLatin1String(style.token) == QLatin1String("booklet"));
            CHECK(area.summary->text().startsWith(QLatin1String(style.summary)));
            CHECK(area.action->text().contains(QLatin1String(style.action)));
            CHECK(shown_whole(*area.action) && shown_whole(*area.key));
            CHECK(!area.action->geometry().intersects(parts.steps->geometry()));
            CHECK(area.key->symbols() == style.key);
            // The scissors stand in the steps that cut and nowhere else.
            const auto& steps = parts.steps->guide().steps;
            bool main_step = false;
            for (const BookAssemblyStep& step : steps) {
              const Drawing drawing(step);
              const BookStepScene scene = drawing.scene();
              const bool cuts = scene == BookStepScene::CutStack || scene == BookStepScene::CutZine ||
                                scene == BookStepScene::TrimOpenEdge;
              CHECK(drawing.all(BookShape::Scissors).size() == (cuts ? 1U : 0U));
              CHECK(drawing.all(BookShape::Cut).size() == (cuts ? 1U : 0U));
              main_step = main_step || scene == style.main_step;
            }
            CHECK(main_step);
            CHECK(wait_for_previews(parts));
            patchy::test::ui::save_widget_artifact(
                ("ui_pdf_book_print_action_" + std::string(style.token) + (right_to_left ? "_rtl" : "")), dialog);
          }
        }
      });
}

// Every card holds its words, with no word broken, in every language Patchy ships; the last card
// can be scrolled to; and the first row is in view as the dialog opens.
void ui_pdf_book_print_steps_fit_every_language() {
  const patchy::test::ui::LanguageRestorer restore;
  auto& localization = patchy::ui::LocalizationManager::instance();
  const auto languages = localization.available_languages();
  CHECK(languages.size() >= 15U);
  int tallest = 0;
  for (const auto& language : languages) {
    CHECK(localization.set_language(language.code, false));
    QApplication::processEvents();  // Qt posts the LanguageChange
    with_book_dialog(
        QStringLiteral("ui_pdf_book_pictures.pdf"), mark_pdf_bytes(single_pages(23)), QStringLiteral("booklet"),
        [&language, &tallest](QDialog& dialog, const BookDialog& parts) {
          const StepsArea area = steps_area(dialog);
          if (!area.complete()) {
            return;
          }
          const auto& steps = *parts.steps;
          const std::string code = language.code.toStdString();
          const auto expect = [&code](bool holds, const std::string& what) {
            if (!holds) {
              std::printf("[INFO] %s: %s\n", code.c_str(), what.c_str());
            }
            CHECK(holds);
          };
          for (int choice = 0; choice < 16; ++choice) {
            parts.style->setCurrentIndex(choice / 4);
            area.direction->setCurrentIndex(choice % 2);
            area.two_sided->setCurrentIndex(choice / 2 % 2);
            QApplication::processEvents();
            const std::string name = "style " + std::to_string(choice / 4) + ", choice " + std::to_string(choice % 4);
            for (const QWidget* part :
                 {static_cast<const QWidget*>(area.summary), static_cast<const QWidget*>(area.action),
                  static_cast<const QWidget*>(area.key)}) {
              expect(shown_whole(*part), name + ": " + part->objectName().toStdString() + " is cut off");
            }
            for (const auto* combo : {parts.style, area.direction}) {
              expect(combo->fontMetrics().horizontalAdvance(combo->currentText()) <= combo->width() - 26,
                     name + ": a choice is cut off");
            }
            const auto& layout = steps.cards_layout();
            const auto& guide = steps.guide();
            CHECK(layout.cards.size() == guide.steps.size());
            QFont bold = steps.widget()->font();
            bold.setBold(true);
            const QFontMetricsF title_letters(bold);
            const QFontMetricsF hint_letters(steps.widget()->font());
            for (std::size_t index = 0; index < layout.cards.size(); ++index) {
              const auto& card = layout.cards[index];
              const std::string where = name + ", step " + std::to_string(index + 1);
              const QRectF inside = card.frame.adjusted(2.0, 2.0, -2.0, -2.0);
              expect(inside.contains(card.title) && inside.contains(card.picture) &&
                         (card.hint.isEmpty() || inside.contains(card.hint)),
                     where + ": something leaves the card");
              expect(card.title.bottom() <= card.picture.top() + 0.01 &&
                         (card.hint.isEmpty() || card.picture.bottom() <= card.hint.top()),
                     where + ": the words run into the drawing");
              expect(card.picture.width() >= 150.0, where + ": the drawing is too small");
              for (const QString& word : guide.steps[index].title.split(QLatin1Char(' '))) {
                expect(breaks_anywhere(word) || title_letters.horizontalAdvance(word) <= card.title.width(),
                       where + ": broken word " + word.toStdString());
              }
              for (const QString& word : guide.steps[index].hint.split(QRegularExpression(QStringLiteral("\\s+")))) {
                expect(breaks_anywhere(word) || hint_letters.horizontalAdvance(word) <= card.hint.width(),
                       where + ": broken word " + word.toStdString());
              }
              for (std::size_t other = 0; other < index; ++other) {
                expect(!layout.cards[other].frame.intersects(card.frame), where + ": two cards overlap");
              }
              expect(layout.tips.isEmpty() || !layout.tips.intersects(card.frame), where + ": the tips lie on a card");
            }
            const double bottom = std::max(layout.cards.back().frame.bottom(), layout.tips.bottom());
            expect(near(bottom, layout.height) && steps.widget()->height() >= layout.height - 0.5 &&
                       steps.verticalScrollBar()->maximum() >=
                           steps.widget()->height() - steps.viewport()->height(),
                   name + ": the last step cannot be reached");
            tallest = std::max(tallest, static_cast<int>(std::ceil(layout.cards.front().frame.height())));
          }
          expect(dialog.width() <= 1240, "the dialog opens wider than 1240");
        });
  }
  std::printf("[INFO] tallest first row %d\n", tallest);
}

// The printed steps: the same cards, one page whatever the language and the paper, letters of a
// size people read, black and gray only, and nothing in the page's outer margin.
void ui_pdf_book_print_steps_page_is_one_readable_page() {
  const patchy::test::ui::LanguageRestorer restore;
  auto& localization = patchy::ui::LocalizationManager::instance();
  QPdfDocument document;
  CHECK(document.load(write_pdf(QStringLiteral("ui_pdf_book_pictures.pdf"), mark_pdf_bytes(single_pages(23)))) ==
        QPdfDocument::Error::None);
  const auto sizes = patchy::ui::book_pdf_page_sizes(document);
  for (const auto& language : localization.available_languages()) {
    CHECK(localization.set_language(language.code, false));
    QApplication::processEvents();
    double smallest = 100.0;
    for (const BookPrintStyle style : kStyles) {
      for (const auto size : {QPageSize::A4, QPageSize::A5}) {
        PdfBookPrintOptions options;
        options.style = style;
        options.paper = size;
        options.manual_duplex = true;
        const auto pages = patchy::ui::book_source_pages(options, sizes);
        const auto guide = patchy::ui::book_assembly_guide(options, patchy::ui::book_imposition_for(options, pages),
                                                           pages, patchy::ui::BookGuideFor::SavedPdf);
        const auto page = patchy::ui::render_book_steps_page(options, guide, 150.0);
        const QSizeF sheet = patchy::ui::book_sheet_points(options);
        CHECK(near(page.image.width(), sheet.width() / 72.0 * 150.0, 1.0) &&
              near(page.image.height(), sheet.height() / 72.0 * 150.0, 1.0));
        smallest = std::min(smallest, page.letters_points);
        CHECK(page.letters_points >= (size == QPageSize::A5 ? 5.5 : 8.0));
        const int margin = static_cast<int>(sheet.height() * 0.05 / 72.0 * 150.0);
        bool gray = true;
        bool margins_empty = true;
        for (int y = 0; y < page.image.height(); ++y) {
          const auto* line = reinterpret_cast<const QRgb*>(page.image.constScanLine(y));
          const bool outside = y < margin || y >= page.image.height() - margin;
          for (int x = 0; x < page.image.width(); ++x) {
            gray = gray && qRed(line[x]) == qGreen(line[x]) && qGreen(line[x]) == qBlue(line[x]);
            if (outside || x < margin || x >= page.image.width() - margin) {
              margins_empty = margins_empty && qGray(line[x]) == 255;
            }
          }
        }
        CHECK(gray && margins_empty);
        if (language.code == QStringLiteral("en") && size == QPageSize::A4) {
          page.image.save(QStringLiteral("test-artifacts/ui_pdf_book_print_steps_page_%1.png")
                              .arg(static_cast<int>(style)));
        }
      }
    }
    std::printf("[INFO] %s: smallest letters %.2f pt\n", language.code.toUtf8().constData(), smallest);
  }
}

// Flipping sheets, and options that leave the steps the same, keep the place in the steps; other
// steps start at the first one.
void ui_pdf_book_print_steps_keep_their_place() {
  with_book_dialog(
      QStringLiteral("ui_pdf_book_pictures.pdf"), mark_pdf_bytes(single_pages(23)), QStringLiteral("booklet"),
      [](QDialog& dialog, const BookDialog& parts) {
        const StepsArea area = steps_area(dialog);
        auto* paper = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintPaperCombo"));
        auto* back_cover = dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintBackCoverCheck"));
        CHECK(paper != nullptr && back_cover != nullptr);
        if (!area.complete() || paper == nullptr || back_cover == nullptr) {
          return;
        }
        dialog.resize(1100, 640);
        QApplication::processEvents();
        auto* scroll = parts.steps->verticalScrollBar();
        CHECK(scroll->maximum() > 60);
        scroll->setValue(60);
        parts.sheet->setValue(3);
        CHECK(scroll->value() == 60);
        paper->setCurrentIndex(paper->findData(QStringLiteral("A4")));
        back_cover->setChecked(true);
        area.direction->setCurrentIndex(1);
        QApplication::processEvents();
        CHECK(scroll->value() == 60);
        // With the keyboard, too: the steps take the focus and scroll to their end.
        parts.steps->setFocus();
        for (int press = 0; press < 40; ++press) {
          patchy::test::ui::send_key(*parts.steps, Qt::Key_PageDown);
        }
        CHECK(scroll->value() == scroll->maximum());
        parts.style->setCurrentIndex(parts.style->findData(QStringLiteral("cut-stack")));
        QApplication::processEvents();
        CHECK(scroll->value() == 0);
      });
}

// With room for every step there is no scroll bar, also when it had to scroll before: beside a bar
// the cards are narrower and may be higher than the room, which must not keep the bar there.
void ui_pdf_book_print_steps_drop_the_scroll_bar() {
  const patchy::test::ui::WindowsStyleScope style;
  QPdfDocument document;
  CHECK(document.load(write_pdf(QStringLiteral("ui_pdf_book_pictures.pdf"), mark_pdf_bytes(single_pages(9)))) ==
        QPdfDocument::Error::None);
  const auto sizes = patchy::ui::book_pdf_page_sizes(document);
  for (const BookPrintStyle book_style : kStyles) {
    for (const bool by_hand : {false, true}) {
      PdfBookPrintOptions options;
      options.style = book_style;
      options.sheets_per_signature = 1;
      options.manual_duplex = by_hand;
      const auto pages = patchy::ui::book_source_pages(options, sizes);
      patchy::ui::BookStepsView view;
      view.show();
      view.set_guide(patchy::ui::book_assembly_guide(options, patchy::ui::book_imposition_for(options, pages), pages));
      for (int width = 620; width <= 1180; width += 20) {
        view.resize(width, 200);
        QApplication::processEvents();
        CHECK(view.verticalScrollBar()->maximum() > 0 && view.verticalScrollBar()->isVisible());
        // Nothing lies under the bar.
        CHECK(view.widget()->width() == view.viewport()->width());
        view.resize(width, view.maximumHeight());
        QApplication::processEvents();
        if (view.verticalScrollBar()->maximum() != 0 || view.widget()->width() != view.width()) {
          throw std::runtime_error(describe(options, 9) + ": still scrolls at a width of " + std::to_string(width));
        }
      }
    }
  }
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_book_picture_ui_tests() {
  return {
      {"ui_pdf_book_print_pictures_make_real_books", ui_pdf_book_print_pictures_make_real_books},
      {"ui_pdf_book_print_says_fold_or_cut", ui_pdf_book_print_says_fold_or_cut},
      {"ui_pdf_book_print_steps_fit_every_language", ui_pdf_book_print_steps_fit_every_language},
      {"ui_pdf_book_print_steps_page_is_one_readable_page", ui_pdf_book_print_steps_page_is_one_readable_page},
      {"ui_pdf_book_print_steps_keep_their_place", ui_pdf_book_print_steps_keep_their_place},
      {"ui_pdf_book_print_steps_drop_the_scroll_bar", ui_pdf_book_print_steps_drop_the_scroll_bar},
  };
}

#else

std::vector<patchy::test::TestCase> pdf_book_picture_ui_tests() {
  return {};
}

#endif
