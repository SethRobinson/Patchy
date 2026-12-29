#pragma once

// Paper for the Print as Book tests (docs/pdf-book-print.md, "Tests"): sheets with two faces of
// real pixels, printers that put ink on them, and what a person does with them afterwards (turn,
// fold, nest, cut, stack), ending in a book that is read leaf by leaf.
//
// It must stay independent of src/core/book_imposition: nothing here knows which page belongs
// where. A printed side goes in as a picture; which page a leaf of the finished book shows, and
// which way up, comes back out of its pixels. Qt-free, shared by the core and the UI suite.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace patchy::test::paper {

// --- Paper ---------------------------------------------------------------------

struct Face {
  int width{0};
  int height{0};
  std::vector<std::uint32_t> pixels;  // 0xRRGGBB

  Face() = default;
  Face(int w, int h, std::uint32_t color = 0xFFFFFFU)
      : width(w), height(h), pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), color) {}
  [[nodiscard]] std::uint32_t at(int x, int y) const {
    return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
  }
  std::uint32_t& at(int x, int y) {
    return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
  }
  friend bool operator==(const Face&, const Face&) = default;
};

// Half a turn in its own plane.
inline Face turned(Face face) {
  std::reverse(face.pixels.begin(), face.pixels.end());
  return face;
}

inline Face part(const Face& face, int x, int y, int width, int height) {
  Face result(width, height);
  for (int row = 0; row < height; ++row) {
    const auto from = face.pixels.begin() + static_cast<std::ptrdiff_t>(y + row) * face.width + x;
    std::copy(from, from + width, result.pixels.begin() + static_cast<std::ptrdiff_t>(row) * width);
  }
  return result;
}

inline Face left_half(const Face& face) { return part(face, 0, 0, face.width / 2, face.height); }
inline Face right_half(const Face& face) {
  return part(face, face.width - face.width / 2, 0, face.width / 2, face.height);
}

// A piece of paper on the table: the face you look at, and the other face as it looks once the
// piece is turned over side to side, the way a page of a book turns.
struct Piece {
  Face up;
  Face down;
  int depth{0};  // folded styles: how many sheets lie outside this one in its fold
};

enum class Move { None, OverSideways, OverEndways, HalfTurn };

inline Piece moved(Piece piece, Move move) {
  switch (move) {
    case Move::None:
      break;
    case Move::OverSideways:
      std::swap(piece.up, piece.down);
      break;
    case Move::OverEndways:  // top edge over bottom edge: sideways, then half a turn
      std::swap(piece.up, piece.down);
      [[fallthrough]];
    case Move::HalfTurn:
      piece.up = turned(std::move(piece.up));
      piece.down = turned(std::move(piece.down));
      break;
  }
  return piece;
}

using Stack = std::vector<Piece>;  // top piece first

// --- Printing -------------------------------------------------------------------

// A printer that turns the paper itself. "Flip on the short edge" (or the long one) says which
// edge the reader turns the sheet over: seen that way, the back is upright.
enum class Flip { ShortEdge, LongEdge };

inline Stack print_two_sided(const std::vector<Face>& sides, Flip flip) {
  if (sides.size() % 2 != 0) {
    throw std::logic_error("an odd number of sides leaves the last sheet half printed");
  }
  Stack sheets;
  for (std::size_t index = 0; index < sides.size(); index += 2) {
    const Face& front = sides[index];
    const Face& back = sides[index + 1];
    // Turning over a left or right edge is sideways; those are the short edges of a sheet
    // that lies on its side.
    const bool short_edges_at_the_sides = front.width > front.height;
    const bool sideways = (flip == Flip::ShortEdge) == short_edges_at_the_sides;
    sheets.push_back({front, sideways ? back : turned(back)});
  }
  return sheets;
}

inline Stack print_one_sided(const std::vector<Face>& sides) {
  Stack sheets;
  for (const Face& side : sides) {
    sheets.push_back({side, Face(side.width, side.height)});
  }
  return sheets;
}

// A printer that prints one side, and the person who puts the pile back into it. A sheet in the
// tray is looked at from above with the edge that goes in first on the left; the top sheet goes
// in first. Real printers differ in all of these.
struct HandPrinter {
  bool prints_on_top{true};         // the tray's upper face gets the ink (else the lower one)
  bool picture_left_goes_first{true};
  bool comes_out_face_up{true};     // printed face up on the output pile (else face down)
};

// How the person puts the pile back: always as one block, sheets neither sorted nor turned one
// by one, with the blank faces where the printer puts its ink.
enum class Reload {
  OtherEdgeFirst,  // the edge that went in first now goes in last
  SameEdgeFirst,   // the edge that went in first goes in first again
};

struct TraySheet {
  Piece piece;
  int number{0};               // the sheet's place in the first pass
  bool first_edge_left{true};  // where the edge that led the first pass is now
};

inline TraySheet moved(TraySheet sheet, Move move) {
  sheet.piece = moved(std::move(sheet.piece), move);
  if (move == Move::OverSideways || move == Move::HalfTurn) {
    sheet.first_edge_left = !sheet.first_edge_left;
  }
  return sheet;
}

inline void print_face(const HandPrinter& printer, Piece& piece, const Face& picture) {
  if (printer.prints_on_top) {
    piece.up = printer.picture_left_goes_first ? picture : turned(picture);
  } else {
    // Seen from below (turned over sideways) the leading edge is on the right.
    piece.down = printer.picture_left_goes_first ? turned(picture) : picture;
  }
}

struct HandPrinted {
  Stack sheets;                      // sheet 1 on top, first side up and upright
  bool last_sheet_went_first{false};  // in the second pass
};

// `second_sides` gets whether the last sheet lies on top of the reloaded pile and returns the
// pictures in the order they are sent.
inline HandPrinted print_by_hand(const HandPrinter& printer, const std::vector<Face>& first_sides, Reload reload,
                                 const std::function<std::vector<Face>(bool last_sheet_on_top)>& second_sides) {
  std::vector<TraySheet> pile;  // the output pile, top first
  for (std::size_t index = 0; index < first_sides.size(); ++index) {
    TraySheet sheet;
    sheet.number = static_cast<int>(index);
    sheet.piece = {Face(first_sides[index].width, first_sides[index].height),
                   Face(first_sides[index].width, first_sides[index].height)};
    print_face(printer, sheet.piece, first_sides[index]);
    if (printer.comes_out_face_up != printer.prints_on_top) {
      sheet = moved(std::move(sheet), Move::OverSideways);  // round the rollers, leading edge first
    }
    pile.insert(pile.begin(), std::move(sheet));
  }
  // The one way to hold the pile that puts the blank faces and the wanted edge where they belong.
  const Face blank(first_sides.at(0).width, first_sides.at(0).height);
  std::vector<TraySheet> tray;
  int ways = 0;
  for (const Move move : {Move::None, Move::OverSideways, Move::OverEndways, Move::HalfTurn}) {
    std::vector<TraySheet> held;
    for (const TraySheet& sheet : pile) {
      held.push_back(moved(sheet, move));
    }
    if (move == Move::OverSideways || move == Move::OverEndways) {
      std::reverse(held.begin(), held.end());
    }
    const TraySheet& top = held.front();
    const bool blank_to_the_ink = (printer.prints_on_top ? top.piece.up : top.piece.down) == blank;
    if (blank_to_the_ink && top.first_edge_left == (reload == Reload::SameEdgeFirst)) {
      tray = std::move(held);
      ++ways;
    }
  }
  if (ways != 1) {
    throw std::logic_error("the pile can be put back in more or fewer than one way");
  }
  HandPrinted result;
  result.last_sheet_went_first = tray.size() > 1 && tray.front().number != 0;
  const std::vector<Face> backs = second_sides(result.last_sheet_went_first);
  if (backs.size() != tray.size()) {
    throw std::logic_error("the second pass does not have one side per sheet");
  }
  for (std::size_t index = 0; index < tray.size(); ++index) {
    print_face(printer, tray[index].piece, backs[index]);
  }
  // Sorted out on the table: sheet 1 on top, every first side up and upright.
  result.sheets.resize(tray.size());
  for (TraySheet& sheet : tray) {
    bool found = false;
    for (const Move move : {Move::None, Move::OverSideways, Move::OverEndways, Move::HalfTurn}) {
      Piece held = moved(sheet.piece, move);
      if (!found && held.up == first_sides[static_cast<std::size_t>(sheet.number)]) {
        result.sheets[static_cast<std::size_t>(sheet.number)] = std::move(held);
        found = true;
      }
    }
    if (!found) {
      throw std::logic_error("a first side was printed over");
    }
  }
  return result;
}

// --- Making the book -----------------------------------------------------------

enum class Edge { Left, Right };

// A finished book (or signature) lying on the table with one of its covers up.
struct Book {
  Stack leaves;
  Edge spine{Edge::Left};
};

inline Book turned_over(const Book& book) {
  Book result;
  result.spine = book.spine == Edge::Left ? Edge::Right : Edge::Left;
  for (auto leaf = book.leaves.rbegin(); leaf != book.leaves.rend(); ++leaf) {
    result.leaves.push_back(moved(*leaf, Move::OverSideways));
  }
  return result;
}

// A stack folded once down the middle, all sheets together, its top face outside. Lies with
// the right half up, so the fold is on the left; turned_over() shows the other cover.
inline Book folded_in_half(const Stack& stack) {
  Book book;
  for (std::size_t sheet = 0; sheet < stack.size(); ++sheet) {
    book.leaves.push_back(
        {right_half(stack[sheet].up), left_half(stack[sheet].down), static_cast<int>(sheet)});
  }
  for (std::size_t sheet = stack.size(); sheet-- > 0;) {
    // The left half went under, so what lay on the table now faces up.
    book.leaves.push_back(
        {right_half(stack[sheet].down), left_half(stack[sheet].up), static_cast<int>(sheet)});
  }
  book.spine = Edge::Left;
  return book;
}

// Every sheet cut down the middle: the left-hand and the right-hand pile, faces as they lay.
inline std::pair<Stack, Stack> cut_in_half(const Stack& stack) {
  std::pair<Stack, Stack> piles;
  for (const Piece& sheet : stack) {
    piles.first.push_back({left_half(sheet.up), right_half(sheet.down)});
    piles.second.push_back({right_half(sheet.up), left_half(sheet.down)});
  }
  return piles;
}

inline Stack put_under(Stack top, const Stack& under) {
  top.insert(top.end(), under.begin(), under.end());
  return top;
}

// The one-sheet zine. The sheet (four columns, two rows, printed side up) is folded in half top
// edge to bottom edge with the print outside, cut along that fold between the first and the last
// column, and its two ends are pushed together. Seen from above the cut opens into a cross: four
// flaps round the middle, and between neighbouring flaps an opening of two panels side by side.
// Folding the flaps together puts one of those openings outside, as the covers.
struct ZineCross {
  struct Opening {
    Face left;
    Face right;
  };
  // Going round: the right panel of one opening and the left panel of the next share a flap.
  std::vector<Opening> openings;
};

inline ZineCross zine_cross(const Piece& sheet) {
  const int width = sheet.up.width / 4;
  const int height = sheet.up.height / 2;
  // The upper half goes behind: seen from the back it stands on its other edge.
  const Face front = part(sheet.up, 0, sheet.up.height - height, sheet.up.width, height);
  const Face back = turned(part(sheet.up, 0, 0, sheet.up.width, height));
  const auto panel = [width, height](const Face& strip, int column) {
    return part(strip, column * (strip.width - width) / 3, 0, width, height);
  };
  ZineCross cross;
  cross.openings.push_back({panel(front, 0), panel(front, 1)});
  cross.openings.push_back({panel(front, 2), panel(front, 3)});
  cross.openings.push_back({panel(back, 0), panel(back, 1)});
  cross.openings.push_back({panel(back, 2), panel(back, 3)});
  return cross;
}

// The flaps folded together with opening `outside` outside, lying with its right panel up.
inline Book folded_zine(const ZineCross& cross, std::size_t outside) {
  Book book;
  const std::size_t count = cross.openings.size();
  for (std::size_t flap = 0; flap < count; ++flap) {
    book.leaves.push_back({cross.openings[(outside + flap) % count].right,
                           cross.openings[(outside + flap + 1) % count].left});
  }
  book.spine = Edge::Left;
  return book;
}

// --- Pages a test can read -------------------------------------------------------

// A test page is blue with a white panel; in it a grid of 5 x 6 squares. The top left square is
// black and the other three corners are white, which gives the way up; rows 2 and 3 hold the
// number in binary, rows 4 and 5 the same inverted. A core test paints it into a Face, a UI test
// writes the same rectangles into a PDF. Fractions of the page, y down.
inline constexpr int kMarkColumns = 5;
inline constexpr int kMarkRows = 6;
inline constexpr double kMarkFrame = 0.12;  // the blue frame, as a fraction of the width
inline constexpr std::uint32_t kMarkBlue = 0x0000FFU;

struct MarkRect {
  double x{0.0};
  double y{0.0};
  double width{0.0};
  double height{0.0};
};

// `aspect` is the page's height over its width.
inline MarkRect mark_panel(double aspect) {
  return {kMarkFrame, kMarkFrame / aspect, 1.0 - 2.0 * kMarkFrame, 1.0 - 2.0 * kMarkFrame / aspect};
}

inline MarkRect mark_square(double aspect, int column, int row) {
  const MarkRect panel = mark_panel(aspect);
  return {panel.x + panel.width * column / kMarkColumns, panel.y + panel.height * row / kMarkRows,
          panel.width / kMarkColumns, panel.height / kMarkRows};
}

inline bool mark_is_black(int number, int column, int row) {
  if (row == 0) {
    return column == 0;
  }
  if (row == kMarkRows - 1) {
    return false;
  }
  const int bit = ((row - 1) % 2) * kMarkColumns + column;
  const bool set = ((number >> bit) & 1) != 0;
  return row <= 2 ? set : !set;
}

// Paints test page `number` over `rect` (pixels) of `face`, clipped to `clip`.
inline void paint_mark_page(Face& face, const MarkRect& rect, const MarkRect& clip, int number, bool upside_down) {
  const double aspect = rect.height / rect.width;
  const MarkRect panel = mark_panel(aspect);
  for (int y = 0; y < face.height; ++y) {
    for (int x = 0; x < face.width; ++x) {
      const double px = x + 0.5;
      const double py = y + 0.5;
      if (px < rect.x || py < rect.y || px >= rect.x + rect.width || py >= rect.y + rect.height || px < clip.x ||
          py < clip.y || px >= clip.x + clip.width || py >= clip.y + clip.height) {
        continue;
      }
      double u = (px - rect.x) / rect.width;
      double v = (py - rect.y) / rect.height;
      if (upside_down) {
        u = 1.0 - u;
        v = 1.0 - v;
      }
      std::uint32_t color = kMarkBlue;
      if (u >= panel.x && v >= panel.y && u < panel.x + panel.width && v < panel.y + panel.height) {
        const int column = std::min(kMarkColumns - 1, static_cast<int>((u - panel.x) / panel.width * kMarkColumns));
        const int row = std::min(kMarkRows - 1, static_cast<int>((v - panel.y) / panel.height * kMarkRows));
        color = mark_is_black(number, column, row) ? 0x000000U : 0xFFFFFFU;
      }
      face.at(x, y) = color;
    }
  }
}

struct PageReading {
  enum class Kind { Blank, Upright, UpsideDown, Unreadable };
  Kind kind{Kind::Blank};
  int number{0};
  // Where the page lies on its face, in pixels.
  int left{0};
  int top{0};
  int right{0};  // one past the last pixel
  int bottom{0};
};

inline PageReading read_page(const Face& face) {
  PageReading reading;
  int left = face.width;
  int top = face.height;
  int right = -1;
  int bottom = -1;
  for (int y = 0; y < face.height; ++y) {
    for (int x = 0; x < face.width; ++x) {
      const std::uint32_t color = face.at(x, y);
      const int red = static_cast<int>((color >> 16) & 0xFFU);
      const int green = static_cast<int>((color >> 8) & 0xFFU);
      const int blue = static_cast<int>(color & 0xFFU);
      if (blue - std::max(red, green) > 128) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
  }
  // A page that ends on the fold can round one pixel past it, onto the face beside it: a sliver
  // that thin is no page (seen on Linux with Qt 6.11.3).
  if (right - left < 1 || bottom - top < 1) {
    return reading;
  }
  reading.left = left;
  reading.top = top;
  reading.right = right + 1;
  reading.bottom = bottom + 1;
  const double width = reading.right - reading.left;
  const double height = reading.bottom - reading.top;
  const auto black = [&](int column, int row, bool upside_down) {
    const MarkRect square = mark_square(height / width, column, row);
    double u = square.x + square.width / 2.0;
    double v = square.y + square.height / 2.0;
    if (upside_down) {
      u = 1.0 - u;
      v = 1.0 - v;
    }
    const std::uint32_t color = face.at(std::clamp(static_cast<int>(left + u * width), 0, face.width - 1),
                                        std::clamp(static_cast<int>(top + v * height), 0, face.height - 1));
    return ((color >> 8) & 0xFFU) < 128U;
  };
  reading.kind = PageReading::Kind::Unreadable;
  for (const bool upside_down : {false, true}) {
    int number = 0;
    for (int bit = 0; bit < 2 * kMarkColumns; ++bit) {
      number |= black(bit % kMarkColumns, 1 + bit / kMarkColumns, upside_down) ? 1 << bit : 0;
    }
    bool matches = true;
    for (int row = 0; row < kMarkRows; ++row) {
      for (int column = 0; column < kMarkColumns; ++column) {
        matches = matches && black(column, row, upside_down) == mark_is_black(number, column, row);
      }
    }
    if (matches) {
      reading.kind = upside_down ? PageReading::Kind::UpsideDown : PageReading::Kind::Upright;
      reading.number = number;
      break;
    }
  }
  return reading;
}

// --- Reading the book ------------------------------------------------------------

// The book opened from the cover that is up: the front of the first leaf, its back, the front
// of the next leaf, and so on.
inline std::vector<PageReading> read_through(const Book& book) {
  std::vector<PageReading> pages;
  for (const Piece& leaf : book.leaves) {
    pages.push_back(read_page(leaf.up));
    pages.push_back(read_page(leaf.down));
  }
  return pages;
}

// The book with the cover that shows page `number` up. Which edge the spine is on then says
// which way the book opens: on the left it reads left to right.
inline bool lay_cover_up(Book& book, int number) {
  for (int side = 0; side < 2; ++side) {
    if (!book.leaves.empty()) {
      const PageReading cover = read_page(book.leaves.front().up);
      if (cover.kind == PageReading::Kind::Upright && cover.number == number) {
        return true;
      }
    }
    book = turned_over(book);
  }
  return false;
}

// --- The assembly steps, style by style ------------------------------------------

enum class Recipe {
  FoldTogether,   // booklet: every sheet nested in one stack, folded once
  FoldInGroups,   // sewn book: groups of sheets folded on their own, folds on one side
  CutAndStack,    // cut down the middle, right-hand pile under the left-hand pile
  FoldAndCutZine  // every sheet its own eight pages
};

// What the reader was promised.
struct Promise {
  std::vector<int> pages;  // the printed page numbers in reading order
  bool right_to_left{false};
  bool last_page_is_back_cover{false};
};

// Follows the steps with sheet 1 on top and every first side up and upright. `bind_at` is the
// edge the steps name for a cut book. Throws when the front cover cannot be brought outside.
inline std::vector<Book> assembled(Recipe recipe, const Stack& sheets, int sheets_per_group, Edge bind_at,
                                   const Promise& promise) {
  const auto no_cover = [] { return std::runtime_error("the front cover is not on the outside of the book"); };
  std::vector<Book> books;
  switch (recipe) {
    case Recipe::FoldTogether: {
      Book book = folded_in_half(sheets);
      if (!lay_cover_up(book, promise.pages.front())) {
        throw no_cover();
      }
      books.push_back(std::move(book));
      break;
    }
    case Recipe::FoldInGroups: {
      Book book;
      for (std::size_t first = 0; first < sheets.size(); first += static_cast<std::size_t>(sheets_per_group)) {
        const std::size_t last = std::min(sheets.size(), first + static_cast<std::size_t>(sheets_per_group));
        Book group = folded_in_half(Stack(sheets.begin() + static_cast<std::ptrdiff_t>(first),
                                          sheets.begin() + static_cast<std::ptrdiff_t>(last)));
        if (first == 0) {
          if (!lay_cover_up(group, promise.pages.front())) {
            throw no_cover();
          }
          book = std::move(group);
          continue;
        }
        // Folds together: the group lies whichever way has its fold on the side of the first's.
        if (group.spine != book.spine) {
          group = turned_over(group);
        }
        book.leaves.insert(book.leaves.end(), group.leaves.begin(), group.leaves.end());
      }
      books.push_back(std::move(book));
      break;
    }
    case Recipe::CutAndStack: {
      const auto [left_pile, right_pile] = cut_in_half(sheets);
      books.push_back({put_under(left_pile, right_pile), bind_at});
      break;
    }
    case Recipe::FoldAndCutZine:
      for (std::size_t sheet = 0; sheet < sheets.size(); ++sheet) {
        const ZineCross cross = zine_cross(sheets[sheet]);
        // The cover to look for: this zine's first page, or its back cover when only that is left.
        const std::size_t first = sheet * 8;
        const bool only_back_cover = promise.last_page_is_back_cover && sheet > 0 && first + 1 == promise.pages.size();
        bool found = false;
        for (std::size_t outside = 0; outside < cross.openings.size() && !found; ++outside) {
          Book book = folded_zine(cross, outside);
          found = first < promise.pages.size() && lay_cover_up(book, promise.pages[first]);
          if (found) {
            books.push_back(only_back_cover ? turned_over(book) : std::move(book));
          }
        }
        if (!found) {
          throw no_cover();
        }
      }
      break;
  }
  return books;
}

// Reads the finished books one after another. Empty when everything is as promised: the front
// cover outside, the spine on the side the reading direction needs, every page upright and in
// order, no more blanks than fill the last sheet, and those only where the dialog says.
inline std::string complaint(const std::vector<Book>& books, const Promise& promise, int pages_per_step) {
  std::vector<PageReading> read;
  for (const Book& book : books) {
    if (book.spine != (promise.right_to_left ? Edge::Right : Edge::Left)) {
      return "the book opens from the wrong side";
    }
    const std::vector<PageReading> pages = read_through(book);
    read.insert(read.end(), pages.begin(), pages.end());
  }
  std::string sequence;
  std::vector<int> numbers;
  bool readable = true;
  for (const PageReading& page : read) {
    readable = readable && (page.kind == PageReading::Kind::Blank || page.kind == PageReading::Kind::Upright);
    numbers.push_back(page.kind == PageReading::Kind::Blank ? 0 : page.number);
    sequence += (sequence.empty() ? "" : " ") + std::to_string(numbers.back()) +
                (page.kind == PageReading::Kind::UpsideDown   ? "(upside down)"
                 : page.kind == PageReading::Kind::Unreadable ? "(unreadable)"
                                                              : "");
  }
  const int count = static_cast<int>(promise.pages.size());
  const int room = (count + pages_per_step - 1) / pages_per_step * pages_per_step;
  std::vector<int> wanted = promise.pages;
  wanted.insert(promise.last_page_is_back_cover && count > 1 ? wanted.end() - 1 : wanted.end(),
                static_cast<std::size_t>(room - count), 0);
  return readable && numbers == wanted ? std::string() : "it reads " + sequence;
}

// Where the pages lie in the finished book. A fitted page touches its spine margin, moved toward
// the spine by `creep` for every sheet outside its own; the other edges keep the outer margin.
inline std::string margin_complaint(const std::vector<Book>& books, double outer, double spine, double creep,
                                    double tolerance) {
  for (const Book& book : books) {
    for (std::size_t leaf = 0; leaf < book.leaves.size(); ++leaf) {
      const Piece& piece = book.leaves[leaf];
      for (const bool turned_page : {false, true}) {
        const Face& face = turned_page ? piece.down : piece.up;
        const PageReading page = read_page(face);
        if (page.kind == PageReading::Kind::Blank) {
          continue;
        }
        const bool spine_left = (book.spine == Edge::Left) != turned_page;
        const double at_spine = spine_left ? page.left : face.width - page.right;
        const double at_edge = spine_left ? face.width - page.right : page.left;
        const double wanted = spine - creep * piece.depth;
        if (std::abs(at_spine - wanted) > tolerance) {
          return "page " + std::to_string(page.number) + " is " + std::to_string(at_spine) +
                 " pixels from the spine, not " + std::to_string(wanted);
        }
        if (at_edge < outer - tolerance || page.top < outer - tolerance ||
            face.height - page.bottom < outer - tolerance) {
          return "page " + std::to_string(page.number) + " runs into the outer margin";
        }
      }
    }
  }
  return {};
}

}  // namespace patchy::test::paper
