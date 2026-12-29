#include "ui/pdf_book_step_pictures.hpp"

#include "ui/theme_palette.hpp"

#include <QApplication>
#include <QFont>
#include <QLineF>
#include <QList>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <utility>

namespace patchy::ui {

namespace {

constexpr double kWidth = 200.0;
constexpr double kHeight = 124.0;
constexpr double kPi = 3.14159265358979323846;
// Standing paper is seen from a little above: what lies farther away sits this much higher.
constexpr double kDepth = 0.42;

QPainterPath line_path(QPointF from, QPointF to) {
  QPainterPath path(from);
  path.lineTo(to);
  return path;
}

QPainterPath quad_path(QPointF at, QPointF across, QPointF down) {
  QPainterPath path(at);
  path.lineTo(at + across);
  path.lineTo(at + across + down);
  path.lineTo(at + down);
  path.closeSubpath();
  return path;
}

// Turns a step's facts into shapes. Drawings run from left to right whatever the reading
// direction; only the paper itself mirrors, because the pages on it do.
class PictureBuilder {
public:
  explicit PictureBuilder(const BookStepPicture& picture) : picture_(picture) {}

  std::vector<BookPictureShape> build() {
    if (picture_.sheets.empty()) {
      return {};
    }
    switch (picture_.scene) {
      case BookStepScene::PrintTwoSided:
      case BookStepScene::PrintOneSided:
      case BookStepScene::PrintFirstSides:
        print();
        break;
      case BookStepScene::ReloadStack:
        reload_stack();
        break;
      case BookStepScene::CheckSheet:
        check_sheet();
        break;
      case BookStepScene::StackSheets:
        stack_sheets();
        break;
      case BookStepScene::StapleSheets:
        staple_sheets();
        break;
      case BookStepScene::FoldSheets:
        fold_sheets();
        break;
      case BookStepScene::TrimOpenEdge:
        trim_open_edge();
        break;
      case BookStepScene::SplitGroups:
        split_groups();
        break;
      case BookStepScene::StackGroups:
        stack_groups();
        break;
      case BookStepScene::BindGroups:
        bind_groups();
        break;
      case BookStepScene::CutStack:
        cut_stack();
        break;
      case BookStepScene::JoinPiles:
        join_piles();
        break;
      case BookStepScene::BindLeaves:
        bind_leaves();
        break;
      case BookStepScene::CreaseZine:
        crease_zine();
        break;
      case BookStepScene::CutZine:
        cut_zine();
        break;
      case BookStepScene::CrossZine:
        cross_zine();
        break;
      case BookStepScene::FoldZine:
        fold_zine();
        break;
    }
    return std::move(shapes_);
  }

private:
  // --- Pieces ---

  void add_path(BookShape shape, QPainterPath path) {
    BookPictureShape added;
    added.shape = shape;
    added.path = std::move(path);
    shapes_.push_back(std::move(added));
  }
  void add_line(BookShape shape, QPointF from, QPointF to) { add_path(shape, line_path(from, to)); }
  void add_sign(BookShape shape, QPointF at, QPointF across, QPointF down = {}, QString text = {}) {
    BookPictureShape added;
    added.shape = shape;
    added.at = at;
    added.across = across;
    added.down = down;
    added.text = std::move(text);
    shapes_.push_back(std::move(added));
  }

  void add_paper(QPointF at, QPointF across, QPointF down, int sheet, bool shaded = false) {
    BookPictureShape paper;
    paper.shape = BookShape::Paper;
    paper.at = at;
    paper.across = across;
    paper.down = down;
    paper.sheet = sheet;
    paper.shaded = shaded;
    shapes_.push_back(std::move(paper));
  }

  // One page. `standing` pages are seen once folded, when none is upside down any more.
  void add_page(const BookPictureSheet& sheet, int cell, bool back, QPointF at, QPointF across, QPointF down,
                bool standing = false, bool shaded = false) {
    const auto& cells = back ? sheet.back : sheet.front;
    if (cell < 0 || cell >= static_cast<int>(cells.size())) {
      add_paper(at, across, down, sheet.number, shaded);
      return;
    }
    BookPictureShape page;
    page.shape = BookShape::Page;
    page.at = at;
    page.across = across;
    page.down = down;
    page.text = cells[static_cast<std::size_t>(cell)].number;
    page.cover = !back && cell == sheet.cover_cell;
    page.upside_down = cells[static_cast<std::size_t>(cell)].upside_down && !standing;
    page.shaded = shaded;
    page.sheet = sheet.number;
    page.cell = cell;
    page.back = back;
    shapes_.push_back(std::move(page));
  }

  // One whole side, `across` and `down` spanning the sheet.
  void add_side(const BookPictureSheet& sheet, bool back, QPointF at, QPointF across, QPointF down) {
    add_pages(sheet, back, 0, picture_.columns, at, across, down);
  }

  // The pages of `count` columns from `first` on, side by side over `across`.
  void add_pages(const BookPictureSheet& sheet, bool back, int first_column, int count, QPointF at, QPointF across,
                 QPointF down, bool shaded = false) {
    const QPointF column = across / count;
    const QPointF row = down / picture_.rows;
    for (int cell = 0; cell < count * picture_.rows; ++cell) {
      add_page(sheet, cell / count * picture_.columns + first_column + cell % count, back,
               at + column * (cell % count) + row * (cell / count), column, row, false, shaded);
    }
    for (int line = 1; line < count; ++line) {
      add_line(BookShape::Divide, at + column * line, at + column * line + down);
    }
    for (int line = 1; line < picture_.rows; ++line) {
      add_line(BookShape::Divide, at + row * line, at + row * line + across);
    }
    add_path(BookShape::Outline, quad_path(at, across, down));
  }

  // A sheet held up, one half folding round behind the other: the half that ends up in front
  // stays, and the arrow passes behind the paper.
  void add_folding_sheet(const BookPictureSheet& sheet, QPointF fold_top, double half, double height) {
    const double side = front_side(sheet);
    const int half_columns = picture_.columns / 2;
    const double radius = half * 1.2;
    QPainterPath round;
    for (int degrees = 172; degrees >= 8; degrees -= 4) {
      const double angle = degrees * kPi / 180.0;
      const QPointF point = fold_top + QPointF(side * std::cos(angle) * radius,
                                               height * 0.2 - std::sin(angle) * radius * kDepth);
      degrees == 172 ? round.moveTo(point) : round.lineTo(point);
    }
    add_path(BookShape::Move, round);
    const QPointF down(0.0, height);
    const QPointF away = fold_top + QPointF(-side * half * 0.6, -half * 0.8 * kDepth);
    const QPointF front = fold_top + QPointF(side * half, 0.0);
    const auto add_half = [&](QPointF outer, bool shaded) {
      const bool right = outer.x() > fold_top.x();
      const QPointF left = right ? fold_top : outer;
      add_pages(sheet, false, right ? half_columns : 0, half_columns, left, (right ? outer : fold_top) - left, down,
                shaded);
    };
    add_half(away, true);
    add_half(front, false);
    add_line(BookShape::Fold, fold_top, fold_top + down);
  }

  // `layers` more sheets showing under a side at `at`, each `step` further out.
  void add_under(QPointF at, QPointF across, QPointF down, int layers, QPointF step) {
    for (int layer = layers; layer >= 1; --layer) {
      add_paper(at + step * layer, across, down, -1);
    }
  }

  void add_scissors(QPointF tip, QPointF direction) { add_sign(BookShape::Scissors, tip, direction); }

  void add_next(double x, double y) { add_line(BookShape::Next, {x, y}, {x + 13.0, y}); }

  // The finished book lying front cover up, its folded edge drawn heavy.
  void add_finished_book(QPointF at, QSizeF size, const BookPictureSheet& sheet, int cell) {
    const double away = picture_.bound_right ? -1.0 : 1.0;
    const QPointF across(size.width(), 0.0);
    const QPointF down(0.0, size.height());
    add_under(at, across, down, 2, {1.8 * away, 1.8});
    add_page(sheet, cell, false, at, across, down, true);
    add_path(BookShape::Outline, quad_path(at, across, down));
    const double spine = picture_.bound_right ? at.x() + size.width() : at.x();
    add_line(BookShape::Spine, {spine, at.y()}, {spine, at.y() + size.height()});
    if (picture_.stapled) {
      add_staples(spine, at.y(), size.height(), 9.0);
    }
  }

  void add_staples(double x, double top, double height, double length) {
    for (const double share : {0.25, 0.75}) {
      add_line(BookShape::Staple, {x, top + height * share - length / 2.0}, {x, top + height * share + length / 2.0});
    }
  }

  [[nodiscard]] QSizeF flat_sheet(double most_width, double most_height) const {
    const double width = std::min(most_width, most_height * picture_.sheet_aspect);
    return {width, width / picture_.sheet_aspect};
  }
  // A page of a sheet folded or cut once, `height` tall.
  [[nodiscard]] QSizeF page_of_height(double height) const {
    return {height * picture_.sheet_aspect / picture_.columns * picture_.rows, height};
  }
  [[nodiscard]] const BookPictureSheet& first() const { return picture_.sheets.front(); }
  [[nodiscard]] int layers(int most) const { return std::clamp(picture_.sheet_count - 1, 0, most); }
  // +1 when the page that ends up in front is right of the fold, -1 when it is left of it.
  [[nodiscard]] double front_side(const BookPictureSheet& sheet) const {
    return sheet.first_page_cell % picture_.columns >= picture_.columns / 2 ? 1.0 : -1.0;
  }
  [[nodiscard]] bool left_some_out(std::size_t index) const {
    return index > 0 && picture_.sheets[index].number > picture_.sheets[index - 1].number + 1;
  }

  // --- Printing ---

  void print() {
    const double body_left = picture_.scene == BookStepScene::PrintTwoSided ? 32.0 : 48.0;
    add_paper({body_left + 20.0, 10.0}, {64.0, 0.0}, {0.0, 34.0}, -1);
    add_sign(BookShape::Printer, {body_left, 34.0}, {104.0, 0.0}, {0.0, 40.0});
    const QPointF at(body_left + 14.0, 66.0);
    const QPointF across(82.0, 0.0);
    const QPointF down(-14.0, 44.0);
    add_side(first(), false, at, across, down);
    if (picture_.scene == BookStepScene::PrintFirstSides) {
      // Just inside the edge that comes out first, which is the one that went in first.
      const QPointF edge = at + down * 0.93;
      add_line(BookShape::EdgeSign, edge + across * 0.01, edge + across * 0.99);
    }
    if (picture_.scene == BookStepScene::PrintTwoSided) {
      // Round and round: the printer turns the paper.
      const QRectF ring(150.0, 38.0, 34.0, 34.0);
      for (const double start : {160.0, -20.0}) {
        QPainterPath arc;
        arc.arcMoveTo(ring, start);
        arc.arcTo(ring, start, -135.0);
        add_path(BookShape::Move, arc);
      }
    }
  }

  void reload_stack() {
    // The sheets in the order they go in, the first one nearest the printer.
    std::vector<const BookPictureSheet*> order;
    for (const BookPictureSheet& sheet : picture_.sheets) {
      order.push_back(&sheet);
    }
    if (picture_.last_sheet_first) {
      std::reverse(order.begin(), order.end());
    }
    const QPointF across(66.0, 0.0);
    const QPointF down(0.0, 48.0);
    const QPointF nearest(52.0, 48.0);
    const QPointF step(20.0, -20.0);
    for (std::size_t index = order.size(); index-- > 0;) {
      const QPointF at = nearest + step * static_cast<double>(index);
      add_paper(at, across, down, order[index]->number);
      const double edge = picture_.same_edge_first ? down.y() - 3.0 : 3.0;
      add_line(BookShape::EdgeSign, at + QPointF(1.0, edge), at + across + QPointF(-1.0, edge));
      add_sign(BookShape::Tag, at + QPointF(across.x() - 9.0, picture_.same_edge_first ? 9.0 : 13.5), {}, {},
               QString::number(order[index]->number + 1));
    }
    add_sign(BookShape::Printer, {34.0, picture_.same_edge_first ? 98.0 : 90.0}, {104.0, 0.0}, {0.0, 30.0});
    add_line(BookShape::Move, {36.0, 46.0}, {36.0, 82.0});
  }

  void check_sheet() {
    const QSizeF sheet = flat_sheet(86.0, 72.0);
    const double top = 74.0 - sheet.height() / 2.0;
    const QPointF across(sheet.width(), 0.0);
    const QPointF down(0.0, sheet.height());
    const QPointF front(5.0, top);
    const QPointF back(kWidth - 5.0 - sheet.width(), top);
    add_side(first(), false, front, across, down);
    add_side(first(), true, back, across, down);
    QPainterPath turn(front + QPointF(sheet.width() * 0.62, -5.0));
    turn.cubicTo(front + QPointF(sheet.width() * 0.8, -32.0), back + QPointF(sheet.width() * 0.2, -32.0),
                 back + QPointF(sheet.width() * 0.38, -6.0));
    add_path(BookShape::Move, turn);
  }

  // --- Stacking ---

  void stack_sheets() {
    const QPointF across(104.0, 0.0);
    const QPointF down(-24.0, 30.0);
    const double count = static_cast<double>(picture_.sheets.size());
    const double step = count > 2.0 ? 39.0 : 46.0;
    const QPointF top(52.0, (kHeight - down.y() - step * (count - 1.0)) / 2.0);
    for (std::size_t index = picture_.sheets.size(); index-- > 0;) {
      const QPointF at = top + QPointF(0.0, step * static_cast<double>(index));
      add_side(picture_.sheets[index], false, at, across, down);
      if (left_some_out(index)) {
        add_sign(BookShape::Dots, at + QPointF(across.x() / 2.0 - 12.0, -4.5), {5.0, 0.0});
      }
    }
    add_line(BookShape::Move, {178.0, 26.0}, {178.0, 98.0});
  }

  void add_block(QPointF at, QPointF across, QPointF down, int sheets, const BookPictureSheet& top) {
    add_under(at, across, down, sheets, {0.0, 2.4});
    add_side(top, false, at, across, down);
  }

  void split_groups() {
    add_block({18.0, 42.0}, {54.0, 0.0}, {-14.0, 20.0}, 6, first());
    add_next(76.0, 56.0);
    const QPointF across(76.0, 0.0);
    const QPointF down(-18.0, 21.0);
    const double count = static_cast<double>(picture_.sheets.size());
    const double step = count > 2.0 ? 41.0 : 52.0;
    const QPointF top(114.0, (kHeight - down.y() - 9.0 - step * (count - 1.0)) / 2.0);
    for (std::size_t index = picture_.sheets.size(); index-- > 0;) {
      const QPointF at = top + QPointF(0.0, step * static_cast<double>(index));
      const int sheets = index < picture_.group_sheets.size() ? picture_.group_sheets[index] : 1;
      add_block(at, across, down, std::clamp(sheets - 1, 0, 3), picture_.sheets[index]);
      if (index == 2 && picture_.group_count > 3) {
        add_sign(BookShape::Dots, at + QPointF(across.x() / 2.0 - 5.0, -5.5), {5.0, 0.0});
      }
    }
  }

  // --- Folding once ---

  // A page standing between the fold and its outer edge.
  void add_standing_page(const BookPictureSheet& sheet, int cell, QPointF fold_top, QPointF outer_top, double height,
                         bool shaded = false) {
    const QPointF left = fold_top.x() < outer_top.x() ? fold_top : outer_top;
    const QPointF right = fold_top.x() < outer_top.x() ? outer_top : fold_top;
    add_page(sheet, cell, false, left, right - left, {0.0, height}, true, shaded);
    add_path(BookShape::Outline, quad_path(left, right - left, {0.0, height}));
  }

  void fold_sheets() {
    const double half = 46.0;
    const double height = std::min(76.0, half * 2.0 / picture_.sheet_aspect);
    const QPointF fold_top(60.0, 70.0 - height / 2.0);
    add_folding_sheet(first(), fold_top, half, height);
    if (picture_.stapled) {
      add_staples(fold_top.x(), fold_top.y(), height, 11.0);
    }
    add_next(122.0, 70.0);
    const QSizeF book(half * 0.92, height * 0.92);
    add_finished_book({picture_.bound_right ? 147.0 : 143.0, 70.0 - book.height() / 2.0}, book, first(),
                      first().first_page_cell);
  }

  void trim_open_edge() {
    const QSizeF page = page_of_height(84.0);
    const QPointF at((kWidth - page.width()) / 2.0, 7.0);
    const double bottom = at.y() + page.height();
    add_finished_book(at, page, first(), first().first_page_cell);
    const double cut = picture_.bound_right ? at.x() + 6.0 : at.x() + page.width() - 6.0;
    add_line(BookShape::Cut, {cut, bottom + 4.0}, {cut, at.y() - 5.0});
    add_scissors({cut, bottom + 4.0}, {0.0, -1.0});
  }

  void staple_sheets() {
    const QSizeF sheet = flat_sheet(128.0, 100.0);
    const QPointF at(12.0, (kHeight - sheet.height()) / 2.0);
    const QPointF across(sheet.width(), 0.0);
    const QPointF down(0.0, sheet.height());
    add_under(at, across, down, layers(3), {2.4, 2.4});
    add_side(first(), false, at, across, down);
    const double middle = at.x() + sheet.width() / 2.0;
    add_line(BookShape::Fold, {middle, at.y()}, {middle, at.y() + sheet.height()});
    add_staples(middle, at.y(), sheet.height(), 14.0);
    add_sign(BookShape::Magnifier, {174.0, 46.0}, {20.0, 0.0}, QPointF(middle, at.y() + sheet.height() * 0.25));
  }

  // --- Groups ---

  // The groups standing side by side, front cover forward, their folds toward the viewer: the
  // first group next to the cover, the others behind it.
  void add_standing_book(QPointF corner, QSizeF cover, double spine_step, int groups, bool marks) {
    const double side = picture_.bound_right ? -1.0 : 1.0;
    const QPointF back(-side * spine_step, -spine_step * 0.36);
    for (int group = groups - 1; group >= 0; --group) {
      const QPointF near = corner + back * group;
      const QPointF far = near + back;
      const QPointF left = near.x() < far.x() ? near : far;
      const QPointF right = near.x() < far.x() ? far : near;
      add_paper(left, right - left, {0.0, cover.height()}, group, true);
      if (marks && group > 0) {
        const double top = 5.0 + (group - 1) * cover.height() * 0.13;
        add_path(BookShape::Collation,
                 quad_path(left + QPointF(0.0, top), right - left, {0.0, cover.height() * 0.09}));
      }
    }
    add_standing_page(first(), first().first_page_cell, corner,
                      corner + QPointF(side * cover.width(), -cover.width() * 0.16), cover.height());
  }

  void stack_groups() {
    const QPointF across(44.0, 0.0);
    const QPointF down(-14.0, 22.0);
    const double count = static_cast<double>(picture_.sheets.size());
    const double step = count > 2.0 ? 40.0 : 50.0;
    const QPointF top(24.0, (kHeight - down.y() - 7.0 - step * (count - 1.0)) / 2.0);
    for (std::size_t index = picture_.sheets.size(); index-- > 0;) {
      const QPointF at = top + QPointF(0.0, step * static_cast<double>(index));
      const BookPictureSheet& sheet = picture_.sheets[index];
      add_under(at, across, down, 3, {0.0, 2.2});
      add_page(sheet, sheet.first_page_cell, false, at, across, down, true);
      add_path(BookShape::Outline, quad_path(at, across, down));
      const QPointF edge = picture_.bound_right ? at + across : at;
      add_line(BookShape::Spine, edge, edge + down);
      if (index == 2 && picture_.group_count > 3) {
        add_sign(BookShape::Dots, at + QPointF(across.x() / 2.0 - 5.0, -5.5), {5.0, 0.0});
      }
    }
    add_line(BookShape::Move, {80.0, 28.0}, {80.0, 96.0});
    add_next(92.0, 62.0);
    const int groups = std::min(picture_.group_count, 5);
    const double spine = 36.0 / groups;
    const double corner = picture_.bound_right ? 158.0 : 150.0;
    add_standing_book({corner, 40.0}, {42.0, 66.0}, std::min(spine, 11.0), groups, picture_.marks);
  }

  void bind_groups() {
    const int groups = std::min(picture_.group_count, 5);
    const double spine = std::min(50.0 / groups, 14.0);
    const double side = picture_.bound_right ? -1.0 : 1.0;
    const QSizeF cover(62.0, 86.0);
    const QPointF corner(100.0 - side * 6.0, 30.0);
    add_standing_book(corner, cover, spine, groups, picture_.marks);
    // The thread crosses every fold and runs on to the needle.
    const QPointF far = corner + QPointF(-side * spine, -spine * 0.36) * groups;
    for (const double share : {0.5, 0.86}) {
      const QPointF drop(0.0, cover.height() * share);
      add_line(BookShape::Stitch, corner + drop, far + drop);
    }
    const QPointF last = far + QPointF(0.0, cover.height() * 0.5);
    const QPointF eye = last + QPointF(-side * 17.0, 4.0);
    QPainterPath thread(last);
    thread.cubicTo(last + QPointF(-side * 5.0, 9.0), eye + QPointF(side * 6.0, 9.0), eye);
    add_path(BookShape::Stitch, thread);
    add_sign(BookShape::Needle, eye, QPointF(-side * 20.0, -30.0));
  }

  // --- Cutting in half ---

  void cut_stack() {
    const QSizeF sheet = flat_sheet(124.0, 86.0);
    const QPointF at(10.0, 5.0 + (86.0 - sheet.height()) / 2.0);
    const QPointF across(sheet.width(), 0.0);
    const QPointF down(0.0, sheet.height());
    add_under(at, across, down, layers(3), {2.4, 2.4});
    add_side(first(), false, at, across, down);
    const double middle = at.x() + sheet.width() / 2.0;
    const double bottom = at.y() + sheet.height();
    // Printed marks show at both ends, so the cut is seen to run from one to the other.
    const double tick = picture_.marks ? 7.0 : 0.0;
    if (picture_.marks) {
      add_line(BookShape::PrintedCut, {middle, at.y()}, {middle, at.y() + tick});
      add_line(BookShape::PrintedCut, {middle, bottom - tick}, {middle, bottom});
    }
    add_line(BookShape::Cut, {middle, bottom - tick}, {middle, at.y() + tick});
    add_scissors({middle, bottom + 4.0}, {0.0, -1.0});
    add_sign(BookShape::NoFold, {169.0, 48.0}, {25.0, 0.0});
  }

  void add_pile(QPointF at, QPointF across, QPointF down, int cell) {
    add_under(at, across, down, 5, {0.0, 2.4});
    add_page(first(), cell, false, at, across, down);
    add_path(BookShape::Outline, quad_path(at, across, down));
  }

  void join_piles() {
    const QPointF across(54.0, 0.0);
    const QPointF down(-18.0, 34.0);
    const QPointF left(38.0, 6.0);
    const QPointF under = left + QPointF(0.0, 62.0);
    const QPointF right(138.0, 34.0);
    add_path(BookShape::Ghost, quad_path(under, across, down));
    add_pile(left, across, down, 0);
    add_pile(right, across, down, 1);
    QPainterPath move(QPointF(124.0, 82.0));
    move.cubicTo(QPointF(118.0, 104.0), QPointF(96.0, 104.0), QPointF(72.0, 88.0));
    add_path(BookShape::Move, move);
  }

  void bind_leaves() {
    const QSizeF page = page_of_height(94.0);
    const double away = picture_.bound_right ? -1.0 : 1.0;
    const QPointF at((kWidth - page.width()) / 2.0 + away * 12.0, 12.0);
    const QPointF across(page.width(), 0.0);
    const QPointF down(0.0, page.height());
    add_under(at, across, down, 3, {away * 2.0, 2.0});
    add_page(first(), first().first_page_cell, false, at, across, down);
    add_path(BookShape::Outline, quad_path(at, across, down));
    const double edge = picture_.bound_right ? at.x() + page.width() : at.x();
    add_line(BookShape::BoundEdge, {edge, at.y()}, {edge, at.y() + page.height()});
    add_sign(BookShape::Brush, {edge - away * 5.0, at.y() + page.height() * 0.42}, {away, 0.12});
  }

  // --- The zine: four columns, two rows, the top one upside down ---

  void crease_zine() {
    const QSizeF sheet = flat_sheet(168.0, 108.0);
    const QPointF at((kWidth - sheet.width()) / 2.0, (kHeight - sheet.height()) / 2.0);
    add_side(first(), false, at, {sheet.width(), 0.0}, {0.0, sheet.height()});
    for (int column = 1; column < picture_.columns; ++column) {
      const double x = at.x() + sheet.width() * column / picture_.columns;
      add_line(BookShape::Fold, {x, at.y()}, {x, at.y() + sheet.height()});
    }
    const double middle = at.y() + sheet.height() / 2.0;
    add_line(BookShape::Fold, {at.x(), middle}, {at.x() + sheet.width(), middle});
  }

  void cut_zine() {
    const BookPictureSheet& sheet = first();
    const double side = front_side(sheet);
    const double half = 36.0;
    const double height = half * 2.0 / picture_.sheet_aspect;
    const QPointF fold_top(47.0, 70.0 - height / 2.0);
    add_folding_sheet(sheet, fold_top, half, height);
    // The printed line runs over the two middle panels: one on each side of the fold.
    const QPointF middle_of_fold = fold_top + QPointF(0.0, height / 2.0);
    add_line(BookShape::PrintedCut, middle_of_fold + QPointF(-side * half * 0.3, -half * 0.4 * kDepth),
             middle_of_fold);
    add_line(BookShape::PrintedCut, middle_of_fold, middle_of_fold + QPointF(side * half / 2.0, 0.0));
    add_next(93.0, 70.0);

    // Folded side to side with the cover's half in front: the cut starts at the fold.
    const QSizeF whole = flat_sheet(122.0, 88.0);
    const QSizeF folded(whole.width() / 2.0, whole.height());
    const QPointF front(side > 0.0 ? 134.0 : 171.0 - folded.width(), 66.0 - folded.height() / 2.0);
    const QPointF across(folded.width(), 0.0);
    const QPointF down(0.0, folded.height());
    add_under(front, across, down, 1, {side * 2.0, 2.0});
    add_pages(sheet, false, side > 0.0 ? picture_.columns / 2 : 0, picture_.columns / 2, front, across, down);
    const double fold = side > 0.0 ? front.x() : front.x() + folded.width();
    const double crease = front.x() + folded.width() / 2.0;
    const double middle = front.y() + folded.height() / 2.0;
    add_line(BookShape::Spine, {fold, front.y()}, {fold, front.y() + folded.height()});
    add_line(BookShape::Fold, {crease, front.y()}, {crease, front.y() + folded.height()});
    add_line(BookShape::Cut, {fold, middle}, {crease, middle});
    add_scissors({fold + side * 3.0, middle}, {side, 0.0});
  }

  // A panel standing on `from` to `to`, seen from the front and a little above.
  void add_panel(int cell, QPointF from, QPointF to, double height, bool shaded = false) {
    add_page(first(), cell, false, from, to - from, {0.0, height}, true, shaded);
    add_path(BookShape::Outline, quad_path(from, to - from, {0.0, height}));
  }

  void cross_zine() {
    // Folded lengthwise with the bottom row in front, the ends pushed in: the two middle
    // panels of each row bulge forward and back.
    const double height = 48.0;
    const double bulge = 19.0 * kDepth;
    const QPointF centre(kWidth / 2.0, 42.0);
    const QPointF left_end = centre + QPointF(-66.0, 0.0);
    const QPointF left = centre + QPointF(-31.0, 0.0);
    const QPointF right = centre + QPointF(31.0, 0.0);
    const QPointF right_end = centre + QPointF(66.0, 0.0);
    const QPointF front = centre + QPointF(0.0, bulge);
    const QPointF back = centre + QPointF(0.0, -bulge);
    add_paper(left, back - left, {0.0, height}, -1, true);
    add_paper(back, right - back, {0.0, height}, -1, true);
    const int row = picture_.columns;
    add_panel(row, left_end, left, height);
    add_panel(row + 3, right, right_end, height);
    add_panel(row + 1, left, front, height);
    add_panel(row + 2, front, right, height);
    add_line(BookShape::Spine, left_end, left);
    add_line(BookShape::Spine, right, right_end);
    add_line(BookShape::Move, {5.0, 104.0}, {54.0, 104.0});
    add_line(BookShape::Move, {195.0, 104.0}, {146.0, 104.0});
  }

  void fold_zine() {
    // The cross seen from the front: the cover's flap stays, the other three swing round behind
    // it, the way that keeps the front and the back cover outside.
    const BookPictureSheet& sheet = first();
    const double side = front_side(sheet);
    const auto column = [side](int from_left) { return side > 0.0 ? from_left : 3 - from_left; };
    const double height = 48.0;
    const double reach = 38.0;
    const QPointF centre(62.0, 44.0);
    const auto arm = [&](double degrees) {
      const double angle = degrees * kPi / 180.0;
      return centre + QPointF(side * std::cos(angle) * reach, -std::sin(angle) * reach * kDepth);
    };
    const int row = picture_.columns;
    add_standing_page(sheet, column(2), centre, arm(66.0), height, true);
    add_standing_page(sheet, row + column(0), centre, arm(160.0), height, true);
    add_standing_page(sheet, row + column(3), centre, arm(340.0), height);
    add_standing_page(sheet, row + column(2), centre, arm(246.0), height, true);
    QPainterPath round;
    for (int degrees = 205; degrees >= 25; degrees -= 5) {
      const double angle = degrees * kPi / 180.0;
      const QPointF point = centre + QPointF(side * std::cos(angle) * 50.0, -6.0 - std::sin(angle) * 26.0);
      degrees == 205 ? round.moveTo(point) : round.lineTo(point);
    }
    add_path(BookShape::Move, round);
    add_next(126.0, 74.0);
    const QSizeF page = page_of_height(64.0);
    add_finished_book({149.0, 42.0}, {std::min(page.width(), 48.0), 64.0}, sheet, sheet.first_page_cell);
  }

  const BookStepPicture& picture_;
  std::vector<BookPictureShape> shapes_;
};

// --- Painting ---

QColor mixed(const QColor& from, const QColor& to, double share) {
  return QColor::fromRgbF(static_cast<float>(from.redF() + (to.redF() - from.redF()) * share),
                          static_cast<float>(from.greenF() + (to.greenF() - from.greenF()) * share),
                          static_cast<float>(from.blueF() + (to.blueF() - from.blueF()) * share));
}

QPen dashes(const QColor& color, double width, const QList<qreal>& pattern) {
  QPen pen(color, width, Qt::CustomDashLine, Qt::FlatCap, Qt::MiterJoin);
  pen.setDashPattern(pattern);
  return pen;
}

QPen solid(const QColor& color, double width) { return {color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin}; }

// Numbers are drawn as shapes, so they lie on the paper as it is turned and stay sharp at any size.
void draw_number(QPainter& painter, const QString& text, QPointF at, QPointF across, QPointF down, const QColor& color,
                 bool upside_down, double most_height) {
  if (text.isEmpty()) {
    return;
  }
  const double width = std::hypot(across.x(), across.y());
  const double height = std::hypot(down.x(), down.y());
  if (width <= 0.0 || height <= 0.0) {
    return;
  }
  QFont font = QApplication::font();
  font.setPixelSize(100);
  font.setBold(true);
  QPainterPath glyphs;
  glyphs.addText(0.0, 0.0, font, text);
  const QRectF ink = glyphs.boundingRect();
  if (ink.isEmpty()) {
    return;
  }
  const double scale = std::min({most_height / ink.height(), height * 0.62 / ink.height(), width * 0.66 / ink.width()});
  QTransform place(across.x() / width, across.y() / width, down.x() / height, down.y() / height, at.x(), at.y());
  place.translate(width / 2.0, height / 2.0);
  place.rotate(upside_down ? 180.0 : 0.0);
  place.scale(scale, scale);
  place.translate(-ink.center().x(), -ink.center().y());
  painter.fillPath(place.map(glyphs), color);
}

// A line with its head at the end of the path, set off from what it crosses.
void draw_arrow(QPainter& painter, const QPainterPath& path, const QColor& color, const QColor& ground, double width,
                double head) {
  const QPointF tip = path.pointAtPercent(1.0);
  const QPointF before = path.pointAtPercent(std::max(0.0, 1.0 - head / std::max(1.0, path.length())));
  const double length = std::max(0.001, std::hypot(tip.x() - before.x(), tip.y() - before.y()));
  const QPointF along = (tip - before) / length;
  const QPointF aside(-along.y(), along.x());
  QPainterPath arrow_head(tip);
  arrow_head.lineTo(tip - along * head + aside * head * 0.62);
  arrow_head.lineTo(tip - along * head - aside * head * 0.62);
  arrow_head.closeSubpath();
  // The line stops inside the head, so the tip stays pointed.
  QPainterPath shaft(path.pointAtPercent(0.0));
  const double end = std::max(0.0, 1.0 - head * 0.7 / std::max(1.0, path.length()));
  for (int step = 1; step <= 32; ++step) {
    shaft.lineTo(path.pointAtPercent(end * step / 32.0));
  }
  painter.setBrush(Qt::NoBrush);
  painter.strokePath(shaft, solid(ground, width + 3.0));
  painter.strokePath(arrow_head, solid(ground, 3.0));
  painter.strokePath(shaft, solid(color, width));
  painter.fillPath(arrow_head, color);
}

// Open scissors with their point at the origin, cutting to the right.
void draw_scissors(QPainter& painter, QPointF at, QPointF direction, const QColor& color, const QColor& ground) {
  painter.save();
  painter.translate(at);
  painter.rotate(std::atan2(direction.y(), direction.x()) * 180.0 / kPi);
  const QPointF pivot(-11.0, 0.0);
  QPainterPath blades;
  QPainterPath grips;
  for (const double side : {-1.0, 1.0}) {
    QPainterPath blade(QPointF(3.0, side * 5.4));
    blade.quadTo(QPointF(-5.0, side * 4.6), pivot + QPointF(-1.6, side * -1.2));
    blade.lineTo(pivot + QPointF(-0.4, side * -2.0));
    blade.closeSubpath();
    blades.addPath(blade);
    // The blade's own handle lies across the pivot.
    grips.moveTo(pivot);
    grips.lineTo(QPointF(-16.4, side * -3.0));
    grips.addEllipse(QPointF(-21.4, side * -5.4), 5.2, 4.0);
  }
  painter.strokePath(blades, solid(ground, 3.2));
  painter.strokePath(grips, solid(ground, 5.2));
  painter.fillPath(blades, color);
  painter.strokePath(blades, solid(color, 0.8));
  painter.strokePath(grips, solid(color, 2.3));
  painter.setPen(Qt::NoPen);
  painter.setBrush(ground);
  painter.drawEllipse(pivot, 1.0, 1.0);
  painter.restore();
}

void draw_printer(QPainter& painter, const BookPictureShape& shape, const BookPictureInks& inks) {
  const QRectF body(shape.at, QSizeF(shape.across.x(), shape.down.y()));
  painter.setPen(solid(inks.line, 1.6));
  painter.setBrush(inks.ground);
  painter.drawRoundedRect(body, 6.0, 6.0);
  painter.drawLine(QPointF(body.left() + 9.0, body.top() + 8.0), QPointF(body.right() - 22.0, body.top() + 8.0));
  painter.setBrush(inks.line);
  painter.drawEllipse(QPointF(body.right() - 11.0, body.top() + 8.0), 1.6, 1.6);
  // The slot the paper comes out of.
  painter.setPen(solid(inks.line, 3.0));
  if (body.height() > 34.0) {
    painter.drawLine(QPointF(body.left() + 9.0, body.bottom() - 9.0), QPointF(body.right() - 9.0, body.bottom() - 9.0));
  }
}

void draw_magnified_staple(QPainter& painter, const BookPictureShape& shape, const BookPictureInks& inks) {
  const double radius = shape.across.x();
  const QPointF target = shape.down;
  const QLineF leader(shape.at, target);
  const QPointF from = leader.pointAt(radius / std::max(radius, leader.length()));
  const QPointF to = leader.pointAt(1.0 - 5.0 / std::max(5.0, leader.length()));
  // Seen both on paper and beside it.
  painter.strokePath(line_path(from, to), solid(inks.ground, 3.6));
  painter.strokePath(line_path(from, to), solid(inks.line, 1.4));
  painter.setPen(solid(inks.line, 1.6));
  painter.setBrush(inks.paper);
  painter.drawEllipse(shape.at, radius, radius);
  QPainterPath staple(shape.at + QPointF(-9.0, 7.5));
  staple.lineTo(shape.at + QPointF(-9.0, -5.0));
  staple.lineTo(shape.at + QPointF(9.0, -5.0));
  staple.lineTo(shape.at + QPointF(9.0, 7.5));
  QPen pen(inks.ink, 3.4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
  painter.strokePath(staple, pen);
}

void draw_no_fold(QPainter& painter, const BookPictureShape& shape, const BookPictureInks& inks) {
  const double radius = shape.across.x();
  // A sheet half folded, struck out.
  const QPointF fold = shape.at + QPointF(-3.0, -10.0);
  const QPointF down(0.0, 23.0);
  const QPainterPath behind = quad_path(fold, QPointF(-11.0, -5.0), down);
  const QPainterPath front = quad_path(fold, QPointF(17.0, 0.0), down);
  painter.setPen(solid(inks.ink, 1.0));
  painter.setBrush(inks.paper_shade);
  painter.drawPath(behind);
  painter.setBrush(inks.paper);
  painter.drawPath(front);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(solid(inks.cut, 3.4));
  painter.drawEllipse(shape.at, radius - 2.0, radius - 2.0);
  const double reach = (radius - 2.0) * std::sqrt(0.5);
  painter.setPen(solid(inks.ground, 5.6));
  painter.drawLine(shape.at + QPointF(-reach * 0.9, -reach * 0.9), shape.at + QPointF(reach * 0.9, reach * 0.9));
  painter.setPen(solid(inks.cut, 3.4));
  painter.drawLine(shape.at + QPointF(-reach, -reach), shape.at + QPointF(reach, reach));
}

// A flat brush with its bristles at the origin, pointing along `across`.
void draw_brush(QPainter& painter, const BookPictureShape& shape, const BookPictureInks& inks) {
  painter.save();
  painter.translate(shape.at);
  painter.rotate(std::atan2(shape.across.y(), shape.across.x()) * 180.0 / kPi);
  painter.setPen(solid(inks.line, 1.4));
  painter.setBrush(inks.line);
  painter.drawRect(QRectF(-9.0, -7.0, 8.0, 14.0));
  painter.setBrush(inks.ground);
  painter.drawRect(QRectF(-15.0, -7.0, 6.0, 14.0));
  QPainterPath handle(QPointF(-15.0, -4.0));
  handle.cubicTo(QPointF(-22.0, -4.0), QPointF(-22.0, -2.2), QPointF(-42.0, -2.6));
  handle.lineTo(QPointF(-42.0, 2.6));
  handle.cubicTo(QPointF(-22.0, 2.2), QPointF(-22.0, 4.0), QPointF(-15.0, 4.0));
  handle.closeSubpath();
  painter.drawPath(handle);
  painter.restore();
}

void draw_shape(QPainter& painter, const BookPictureShape& shape, const BookPictureInks& inks) {
  switch (shape.shape) {
    case BookShape::Page: {
      const QColor paper = shape.cover ? inks.cover : shape.shaded ? inks.paper_shade : inks.paper;
      painter.fillPath(quad_path(shape.at, shape.across, shape.down), paper);
      draw_number(painter, shape.text, shape.at, shape.across, shape.down, shape.cover ? inks.cover_text : inks.ink,
                  shape.upside_down, 26.0);
      break;
    }
    case BookShape::Paper: {
      const QPainterPath quad = quad_path(shape.at, shape.across, shape.down);
      painter.fillPath(quad, shape.shaded ? inks.paper_shade : inks.paper);
      painter.strokePath(quad, solid(inks.ink, 1.0));
      break;
    }
    case BookShape::Outline:
      painter.strokePath(shape.path, solid(inks.ink, 1.1));
      break;
    case BookShape::Fold:
      painter.strokePath(shape.path, solid(inks.paper, 2.6));
      painter.strokePath(shape.path, dashes(inks.ink, 1.6, {5.0, 2.0, 1.2, 2.0}));
      break;
    case BookShape::Divide:
      painter.strokePath(shape.path, solid(mixed(inks.paper, inks.ink, 0.35), 0.7));
      break;
    case BookShape::Spine:
      painter.strokePath(shape.path, solid(inks.ink, 5.0));
      painter.strokePath(shape.path, solid(inks.paper, 2.6));
      break;
    case BookShape::Cut:
      painter.strokePath(shape.path, solid(inks.paper, 5.0));
      painter.strokePath(shape.path, dashes(inks.cut, 2.8, {2.4, 1.3}));
      break;
    case BookShape::Scissors:
      draw_scissors(painter, shape.at, shape.across, inks.cut, inks.ground);
      break;
    case BookShape::PrintedCut:
      painter.strokePath(shape.path, solid(inks.paper, 3.0));
      painter.strokePath(shape.path, solid(inks.ink, 1.6));
      break;
    case BookShape::Staple:
      painter.strokePath(shape.path, solid(inks.paper, 6.0));
      painter.strokePath(shape.path, solid(inks.ink, 3.6));
      break;
    case BookShape::BoundEdge: {
      const QPointF from = shape.path.pointAtPercent(0.0);
      const QPointF to = shape.path.pointAtPercent(1.0);
      const QRectF band(QPointF(from.x() - 4.0, from.y()), QPointF(to.x() + 4.0, to.y()));
      painter.fillRect(band, inks.paper);
      painter.save();
      painter.setClipRect(band, Qt::IntersectClip);
      painter.setPen(solid(inks.ink, 1.5));
      for (double y = band.top() - 8.0; y < band.bottom(); y += 5.0) {
        painter.drawLine(QPointF(band.left(), y + 8.0), QPointF(band.right(), y));
      }
      painter.restore();
      painter.setBrush(Qt::NoBrush);
      painter.setPen(solid(inks.ink, 1.2));
      painter.drawRect(band);
      break;
    }
    case BookShape::Stitch:
      painter.strokePath(shape.path, solid(inks.ink, 3.4));
      painter.strokePath(shape.path, solid(inks.line, 1.6));
      break;
    case BookShape::Collation:
      painter.fillPath(shape.path, inks.ink);
      break;
    case BookShape::EdgeSign: {
      QPen pen(inks.ink, 5.0, Qt::SolidLine, Qt::FlatCap);
      painter.strokePath(shape.path, pen);
      break;
    }
    case BookShape::Move:
      draw_arrow(painter, shape.path, inks.move, inks.ground, 3.0, 9.5);
      break;
    case BookShape::Next:
      draw_arrow(painter, shape.path, inks.faint, inks.ground, 2.0, 6.5);
      break;
    case BookShape::Ghost:
      painter.strokePath(shape.path, dashes(inks.faint, 1.4, {1.0, 2.2}));
      break;
    case BookShape::Tag: {
      const double half = shape.text.size() > 2 ? 9.5 : 6.5;
      const QRectF tag(shape.at.x() - half, shape.at.y() - 6.0, 2.0 * half, 12.0);
      painter.setPen(solid(inks.ink, 1.2));
      painter.setBrush(inks.paper);
      painter.drawRoundedRect(tag, 3.0, 3.0);
      draw_number(painter, shape.text, tag.topLeft(), {tag.width(), 0.0}, {0.0, tag.height()}, inks.ink, false, 7.5);
      break;
    }
    case BookShape::Dots:
      painter.setPen(Qt::NoPen);
      painter.setBrush(inks.line);
      for (int dot = 0; dot < 3; ++dot) {
        painter.drawEllipse(shape.at + shape.across * dot, 1.4, 1.4);
      }
      break;
    case BookShape::Printer:
      draw_printer(painter, shape, inks);
      break;
    case BookShape::Magnifier:
      draw_magnified_staple(painter, shape, inks);
      break;
    case BookShape::Needle: {
      // Thick at the eye, where the thread ends, and sharp at the other end.
      const double length = std::max(1.0, std::hypot(shape.across.x(), shape.across.y()));
      const QPointF along = shape.across / length;
      const QPointF aside(-along.y() * 2.4, along.x() * 2.4);
      const QPointF end = shape.at - along * 3.5;
      QPainterPath needle(shape.at + shape.across);
      needle.lineTo(shape.at + aside);
      needle.quadTo(end + aside, end);
      needle.quadTo(end - aside, shape.at - aside);
      needle.closeSubpath();
      painter.strokePath(needle, solid(inks.ground, 2.4));
      painter.fillPath(needle, inks.line);
      painter.setPen(solid(inks.ground, 1.5));
      painter.drawLine(shape.at - along * 0.8, shape.at + along * 3.2);
      break;
    }
    case BookShape::Brush:
      draw_brush(painter, shape, inks);
      break;
    case BookShape::NoFold:
      draw_no_fold(painter, shape, inks);
      break;
  }
}

}  // namespace

QSizeF book_picture_size() { return {kWidth, kHeight}; }

std::vector<BookPictureShape> book_picture_shapes(const BookStepPicture& picture) {
  return PictureBuilder(picture).build();
}

BookPictureInks theme_book_picture_inks() {
  // Paper is the lighter of the text and its field, print the darker, so a sheet reads as
  // paper in every scheme.
  const QColor text = theme().text_primary;
  const QColor field = theme().field_bg;
  const bool dark = text.lightnessF() > field.lightnessF();
  BookPictureInks inks;
  inks.paper = dark ? text : field;
  inks.ink = dark ? field : text;
  inks.paper_shade = mixed(inks.paper, inks.ink, 0.2);
  inks.line = text;
  inks.ground = theme().panel_inset_bg;
  inks.faint = mixed(text, inks.ground, 0.35);
  inks.cover = theme().accent;
  inks.cover_text = theme().text_on_accent;
  inks.cut = theme().status_warning_fill;
  inks.move = theme().icon_accent;
  return inks;
}

BookPictureInks printed_book_picture_inks() {
  const QColor black(0, 0, 0);        // color-literal-ok: printed ink
  const QColor white(255, 255, 255);  // color-literal-ok: the paper
  BookPictureInks inks;
  inks.paper = white;
  inks.paper_shade = mixed(white, black, 0.14);
  inks.ink = black;
  inks.line = black;
  inks.faint = mixed(white, black, 0.6);
  inks.cover = mixed(white, black, 0.62);
  inks.cover_text = white;
  inks.cut = black;
  inks.move = black;
  inks.ground = white;
  return inks;
}

void paint_book_picture(QPainter& painter, const QRectF& target, const std::vector<BookPictureShape>& shapes,
                        const BookPictureInks& inks) {
  const double scale = std::min(target.width() / kWidth, target.height() / kHeight);
  if (scale <= 0.0) {
    return;
  }
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.translate(target.center());
  painter.scale(scale, scale);
  painter.translate(-kWidth / 2.0, -kHeight / 2.0);
  for (const BookPictureShape& shape : shapes) {
    painter.save();
    draw_shape(painter, shape, inks);
    painter.restore();
  }
  painter.restore();
}

void paint_book_picture_symbol(QPainter& painter, const QRectF& target, BookShape shape, const BookPictureInks& inks) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const double middle = target.center().y();
  if (shape == BookShape::Cut) {
    const double scale = target.height() / 17.0;
    const QPointF tip(target.left() + 27.0 * scale, middle);
    painter.strokePath(line_path(tip, {target.right(), middle}), dashes(inks.cut, 2.8 * scale, {2.4, 1.3}));
    painter.save();
    painter.translate(tip);
    painter.scale(scale, scale);
    draw_scissors(painter, {}, {1.0, 0.0}, inks.cut, inks.ground);
    painter.restore();
  } else if (shape == BookShape::Fold) {
    painter.strokePath(line_path({target.left(), middle}, {target.right(), middle}),
                       dashes(inks.line, std::max(1.0, target.height() / 9.0), {5.0, 2.0, 1.2, 2.0}));
  } else {
    painter.setPen(Qt::NoPen);
    painter.setBrush(inks.cover);
    painter.drawRect(target);
  }
  painter.restore();
}

}  // namespace patchy::ui
