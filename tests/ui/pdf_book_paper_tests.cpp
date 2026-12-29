// Print as Book, read back from the finished book (docs/pdf-book-print.md, "Tests"): the sides
// Patchy renders, saves and prints go onto model sheets (tests/book_paper_model.hpp), which are
// folded, cut and stacked as the dialog's steps say.

#include "test_harness.hpp"
#include "ui_test_groups.hpp"

#if defined(PATCHY_HAVE_QT_PDF)

#include "book_paper_model.hpp"
#include "core/book_imposition.hpp"
#include "pdf_book_paper_test_support.hpp"
#include "pdf_viewer_test_support.hpp"
#include "ui/pdf_book_print_dialog.hpp"
#include "ui/pdf_book_printer.hpp"
#include "ui_test_support.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QImage>
#include <QMessageBox>
#include <QPdfDocument>
#include <QPrinter>
#include <QPushButton>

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
using patchy::BookSpreads;
using patchy::test::ui::when_dialog_visible;
using patchy::test::ui::book_paper_support::face_from;
using patchy::test::ui::book_paper_support::mark_pdf_bytes;
using patchy::test::ui::book_paper_support::promise_for;
using patchy::test::ui::book_paper_support::single_pages;
using patchy::test::ui::book_paper_support::write_pdf;
using patchy::test::ui::pdf_viewer_support::BookDialog;
using patchy::test::ui::pdf_viewer_support::steps_text;
using patchy::test::ui::pdf_viewer_support::with_book_dialog;
using patchy::ui::PdfBookPrintOptions;

constexpr double kPointsPerMm = 72.0 / 25.4;

// A scanned booklet of `count` (even) pages laid flat, the outside of its cover first: the back
// cover beside the front cover, then 2-3, 4-5, each as they lie in a book of that direction.
std::vector<std::vector<int>> scanned_spreads(int count, bool right_to_left) {
  std::vector<std::vector<int>> pages{{count, 1}};
  for (int page = 2; page < count; page += 2) {
    pages.push_back({page, page + 1});
  }
  if (right_to_left) {
    for (auto& spread : pages) {
      std::swap(spread[0], spread[1]);
    }
  }
  return pages;
}

// Every page of a printed or saved file at one pixel per point, as the printer gets it.
std::vector<paper::Face> file_sides(const QString& path) {
  std::vector<paper::Face> sides;
  QPdfDocument document;
  CHECK(document.load(path) == QPdfDocument::Error::None);
  for (int page = 0; page < document.pageCount(); ++page) {
    const QSizeF size = document.pagePointSize(page);
    CHECK(size.width() > size.height());
    sides.push_back(face_from(document.render(page, QSize(qRound(size.width()), qRound(size.height())))));
  }
  return sides;
}

paper::Recipe recipe_for(BookPrintStyle style) {
  switch (style) {
    case BookPrintStyle::Signatures:
      return paper::Recipe::FoldInGroups;
    case BookPrintStyle::CutAndStack:
      return paper::Recipe::CutAndStack;
    case BookPrintStyle::MiniZine:
      return paper::Recipe::FoldAndCutZine;
    case BookPrintStyle::Booklet:
      break;
  }
  return paper::Recipe::FoldTogether;
}

std::string describe(const PdfBookPrintOptions& options, int pages) {
  const char* names[] = {"booklet", "sewn book", "cut and stack", "zine"};
  return std::string(names[static_cast<int>(options.style)]) + ", " + std::to_string(pages) + " pages" +
         (options.right_to_left ? ", right to left" : "") + (options.last_page_is_back_cover ? ", back cover" : "") +
         (options.manual_duplex ? ", by hand" : "") + (options.reverse_backs ? ", last sheet first" : "") +
         (options.turn_backs ? ", backs turned" : "") + (options.spreads != BookSpreads::None ? ", spreads" : "");
}

// Makes the book the way `steps` say and reads it. `sheets` lie with sheet 1 on top.
std::vector<paper::Book> check_book(const PdfBookPrintOptions& options, int pages, const paper::Stack& sheets,
                                    const QString& steps, const std::string& printed) {
  const std::string name = describe(options, pages) + ", " + printed + ": ";
  // The steps name the edge a cut book is bound at, and the side a folded one has its fold on.
  const bool cut = options.style == BookPrintStyle::CutAndStack;
  const QString left = cut ? QStringLiteral("Bind along the left edge") : QStringLiteral("the fold is on the left");
  const QString right = cut ? QStringLiteral("Bind along the right edge") : QStringLiteral("the fold is on the right");
  if (steps.contains(left) == steps.contains(right)) {
    throw std::runtime_error(name + "the steps do not name one bound edge");
  }
  const paper::Edge bound = steps.contains(left) ? paper::Edge::Left : paper::Edge::Right;
  const paper::Promise promise = promise_for(options, pages);
  std::vector<paper::Book> books;
  std::string wrong;
  try {
    books = paper::assembled(recipe_for(options.style), sheets, options.sheets_per_signature, bound, promise);
    wrong = paper::complaint(books, promise, options.style == BookPrintStyle::MiniZine ? 8 : 4);
    if (wrong.empty() && books.front().spine != bound) {
      wrong = "the fold is not where the steps say";
    }
  } catch (const std::runtime_error& error) {
    wrong = error.what();
  }
  if (!wrong.empty()) {
    throw std::runtime_error(name + wrong);
  }
  return books;
}

QString guide_text(const PdfBookPrintOptions& options, QPdfDocument& document,
                   patchy::ui::BookGuideFor target = patchy::ui::BookGuideFor::Printing) {
  const auto pages = patchy::ui::book_source_pages(options, patchy::ui::book_pdf_page_sizes(document));
  return patchy::ui::book_assembly_text(
      patchy::ui::book_assembly_guide(options, patchy::ui::book_imposition_for(options, pages), pages, target));
}

const std::vector<BookPrintStyle> kStyles{BookPrintStyle::Booklet, BookPrintStyle::Signatures,
                                          BookPrintStyle::CutAndStack, BookPrintStyle::MiniZine};

bool has_ink(const paper::Face& face, int x, int y) {
  return ((face.at(std::clamp(x, 0, face.width - 1), std::clamp(y, 0, face.height - 1)) >> 8) & 0xFFU) < 235U;
}

// A fold or cut tick at the middle of the top or the bottom edge (it may be dashed).
bool has_middle_tick(const paper::Face& face, bool top) {
  for (int y = 0; y < 6; ++y) {
    for (const int x : {face.width / 2 - 1, face.width / 2}) {
      if (has_ink(face, x, top ? y : face.height - 1 - y)) {
        return true;
      }
    }
  }
  return false;
}

// The rendered sides of every style, direction and remainder make the book; its pages keep the
// spine margin, less the shift for paper thickness, and the marks lie on the fold or the cut.
void ui_pdf_book_print_rendered_sides_make_real_books() {
  for (const int count : {1, 4, 5, 6, 7, 8, 9, 17}) {
    QPdfDocument document;
    CHECK(document.load(write_pdf(QStringLiteral("ui_pdf_book_paper.pdf"), mark_pdf_bytes(single_pages(count)))) ==
          QPdfDocument::Error::None);
    for (const BookPrintStyle style : kStyles) {
      for (int choice = 0; choice < 4; ++choice) {
        PdfBookPrintOptions options;
        options.style = style;
        options.sheets_per_signature = 2;
        options.paper = QPageSize::A4;
        options.right_to_left = (choice & 1) != 0;
        options.last_page_is_back_cover = (choice & 2) != 0;
        options.spine_margin_mm = 6.0;
        options.paper_thickness_mm = 1.0;
        const auto pages = patchy::ui::book_source_pages(options, patchy::ui::book_pdf_page_sizes(document));
        const auto imposition = patchy::ui::book_imposition_for(options, pages);
        std::vector<paper::Face> sides;
        for (int sheet = 0; sheet < static_cast<int>(imposition.sheets.size()); ++sheet) {
          for (int back = 0; back < (imposition.two_sided ? 2 : 1); ++back) {
            sides.push_back(face_from(patchy::ui::render_book_sheet_side(document, options, imposition, pages, sheet,
                                                                         back != 0, 72.0)));
          }
          const paper::Face& front = sides[sides.size() - (imposition.two_sided ? 2 : 1)];
          // The tick at the middle of the top and bottom edge; the zine's cut spans its two
          // middle panels and no more.
          CHECK(has_middle_tick(front, true) && has_middle_tick(front, false));
          if (style == BookPrintStyle::MiniZine) {
            const auto cut_at = [&front](double x) {
              const int column = static_cast<int>(front.width * x);
              return has_ink(front, column, front.height / 2 - 1) || has_ink(front, column, front.height / 2);
            };
            CHECK(cut_at(0.26) && cut_at(0.5) && cut_at(0.74) && !cut_at(0.23) && !cut_at(0.77));
          }
        }
        const paper::Stack sheets = imposition.two_sided ? paper::print_two_sided(sides, paper::Flip::ShortEdge)
                                                         : paper::print_one_sided(sides);
        const auto books = check_book(options, count, sheets, guide_text(options, document), "rendered");
        const bool nested = style == BookPrintStyle::Booklet || style == BookPrintStyle::Signatures;
        const std::string margins =
            paper::margin_complaint(books, 5.0 * kPointsPerMm, 6.0 * kPointsPerMm, nested ? kPointsPerMm : 0.0, 2.0);
        if (!margins.empty()) {
          throw std::runtime_error(describe(options, count) + ": " + margins);
        }
        if (style != BookPrintStyle::Signatures) {
          continue;
        }
        // The black blocks down the folded spine: none on the first group, then one step lower
        // for each group.
        int last_top = 0;
        for (std::size_t leaf = 0; leaf < books[0].leaves.size(); leaf += 4) {
          const paper::Face& outside = books[0].leaves[leaf].up;
          const int at_fold = books[0].spine == paper::Edge::Left ? 1 : outside.width - 2;
          int top = 0;
          for (int y = 20; y < outside.height - 20 && top == 0; ++y) {
            top = has_ink(outside, at_fold, y - 3) && has_ink(outside, at_fold, y + 3) ? y : 0;
          }
          CHECK((leaf == 0) == (top == 0));
          CHECK(leaf < 8 || top > last_top + 10);
          last_top = top;
        }
      }
    }
  }
}

// Two-page spreads: the halves of a booklet scanned flat, outside of the cover first, and wide
// pages between tall ones.
void ui_pdf_book_print_split_spreads_make_real_books() {
  for (const bool right_to_left : {false, true}) {
    std::vector<std::vector<int>> tall_covers{{1}, {2, 3}, {4, 5}, {6, 7}, {8}, {9}};
    if (right_to_left) {
      for (auto& page : tall_covers) {
        std::reverse(page.begin(), page.end());
      }
    }
    struct Source {
      BookSpreads spreads;
      std::vector<std::vector<int>> pages;
      int count;
    };
    for (const Source& source : {Source{BookSpreads::SplitCoverSpread, scanned_spreads(8, right_to_left), 8},
                                 Source{BookSpreads::SplitCoverSpread, scanned_spreads(6, right_to_left), 6},
                                 Source{BookSpreads::Split, tall_covers, 9}}) {
      QPdfDocument document;
      CHECK(document.load(write_pdf(QStringLiteral("ui_pdf_book_paper_spreads.pdf"), mark_pdf_bytes(source.pages))) ==
            QPdfDocument::Error::None);
      for (const BookPrintStyle style : kStyles) {
        PdfBookPrintOptions options;
        options.style = style;
        options.sheets_per_signature = 1;
        options.paper = QPageSize::A4;
        options.spreads = source.spreads;
        options.right_to_left = right_to_left;
        const auto pages = patchy::ui::book_source_pages(options, patchy::ui::book_pdf_page_sizes(document));
        const auto imposition = patchy::ui::book_imposition_for(options, pages);
        std::vector<paper::Face> sides;
        for (int sheet = 0; sheet < static_cast<int>(imposition.sheets.size()); ++sheet) {
          for (int back = 0; back < (imposition.two_sided ? 2 : 1); ++back) {
            sides.push_back(face_from(patchy::ui::render_book_sheet_side(document, options, imposition, pages, sheet,
                                                                         back != 0, 72.0)));
          }
        }
        const QString steps = guide_text(options, document);
        // A cover spread promises that its back cover stays the back cover.
        options.last_page_is_back_cover = source.spreads == BookSpreads::SplitCoverSpread;
        (void)check_book(options, source.count, imposition.two_sided
                                                    ? paper::print_two_sided(sides, paper::Flip::ShortEdge)
                                                    : paper::print_one_sided(sides),
                         steps, "split");
      }
    }
  }
}

// A saved book printed by another program: the steps page in the file says how, for each choice.
void ui_pdf_book_print_saved_pdf_makes_real_books() {
  constexpr int kPages = 9;
  QPdfDocument document;
  CHECK(document.load(write_pdf(QStringLiteral("ui_pdf_book_paper.pdf"), mark_pdf_bytes(single_pages(kPages)))) ==
        QPdfDocument::Error::None);
  const QString out = QStringLiteral("test-artifacts/ui_pdf_book_paper_saved.pdf");
  for (const BookPrintStyle style : kStyles) {
    for (int choice = 0; choice < 8; ++choice) {
      PdfBookPrintOptions options;
      options.style = style;
      options.sheets_per_signature = 2;
      options.paper = QPageSize::A4;
      options.dpi = 72;
      options.right_to_left = (choice & 1) != 0;
      options.turn_backs = (choice & 2) != 0;
      options.manual_duplex = (choice & 4) != 0;
      options.reverse_backs = options.manual_duplex;  // the file keeps its order whatever this says
      options.steps_page = true;
      const bool zine = style == BookPrintStyle::MiniZine;
      if (zine && choice > 1) {
        continue;
      }
      const auto written = patchy::ui::write_pdf_book(document, options, out);
      CHECK(written.ok);
      const QString steps = guide_text(options, document, patchy::ui::BookGuideFor::SavedPdf);
      std::vector<paper::Face> sides = file_sides(out);
      CHECK(static_cast<int>(sides.size()) == written.pages);
      sides.pop_back();  // the steps page: the steps say which pages are sheets
      const int count = static_cast<int>(sides.size());
      // Nothing in it sends the reader to Patchy's own controls or print window.
      for (const char* control : {"Two-sided printing", "Backs print upside down", "last sheet first", "Patchy"}) {
        CHECK(!steps.contains(QLatin1String(control)));
      }
      paper::Stack sheets;
      if (zine) {
        CHECK(steps.contains(QStringLiteral("Print pages 1 to %1 of this PDF at actual size.").arg(count)));
        sheets = paper::print_one_sided(sides);
      } else if (!options.manual_duplex) {
        CHECK(steps.contains(QStringLiteral("Print pages 1 to %1 of this PDF").arg(count)));
        const bool short_edge = steps.contains(QStringLiteral("flipped on the short edge"));
        CHECK(short_edge != steps.contains(QStringLiteral("flipped on the long edge")));
        sheets = paper::print_two_sided(sides, short_edge ? paper::Flip::ShortEdge : paper::Flip::LongEdge);
      } else {
        CHECK(steps.contains(QStringLiteral("odd pages of this PDF, 1 to %1,").arg(count - 1)));
        CHECK(steps.contains(QStringLiteral("even pages, 2 to %1.").arg(count)));
        CHECK(steps.contains(QStringLiteral("Sheet 1 goes in first.")));
        const bool same_edge = steps.contains(QStringLiteral("goes in first again."));
        CHECK(same_edge != steps.contains(QStringLiteral("now goes in last.")));
        std::vector<paper::Face> odd;
        std::vector<paper::Face> even;
        for (int side = 0; side < count; ++side) {
          (side % 2 == 0 ? odd : even).push_back(sides[static_cast<std::size_t>(side)]);
        }
        sheets = paper::print_by_hand({}, odd,
                                      same_edge ? paper::Reload::SameEdgeFirst : paper::Reload::OtherEdgeFirst,
                                      [&even](bool last_sheet_on_top) {
                                        auto backs = even;
                                        if (last_sheet_on_top) {  // "print the even pages in reverse order"
                                          std::reverse(backs.begin(), backs.end());
                                        }
                                        return backs;
                                      })
                     .sheets;
      }
      (void)check_book(options, kPages, sheets, steps, "saved");
    }
  }
}

// Print... itself, through the dialog and QPrinter into a file: what each choice sends, put
// together as the steps on screen say.
void ui_pdf_book_print_printed_sheets_make_real_books() {
  constexpr int kPages = 9;
  const QString output = QStringLiteral("test-artifacts/ui_pdf_book_paper_printed.pdf");
  QPrinter::DuplexMode chosen = QPrinter::DuplexNone;
  patchy::ui::PdfBookPrintStart start;
  start.pick_printer = [&](QWidget*, QPrinter& printer, patchy::ui::BookPrinterFacts& facts) {
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(output);
    printer.setPageSize(QPageSize(QPageSize::Letter));
    printer.setPageOrientation(QPageLayout::Portrait);
    facts.name = QStringLiteral("Printer");
    facts.duplex_modes = {QPrinter::DuplexNone, QPrinter::DuplexLongSide, QPrinter::DuplexShortSide};
    facts.page_sizes = {QPageSize(QPageSize::A4)};
    return true;
  };
  int books = 0;
  with_book_dialog(
      QStringLiteral("ui_pdf_book_paper.pdf"), mark_pdf_bytes(single_pages(kPages)), QStringLiteral("booklet"),
      [&](QDialog& dialog, const BookDialog& parts) {
        auto* print = dialog.findChild<QPushButton*>(QStringLiteral("pdfBookPrintPrintButton"));
        auto* two_sided = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintTwoSidedCombo"));
        auto* direction = dialog.findChild<QComboBox*>(QStringLiteral("pdfBookPrintDirectionCombo"));
        auto* reverse = dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintReverseBacksCheck"));
        auto* turned = dialog.findChild<QCheckBox*>(QStringLiteral("pdfBookPrintTurnBacksCheck"));
        CHECK(print != nullptr && two_sided != nullptr && direction != nullptr && reverse != nullptr &&
              turned != nullptr);
        if (print == nullptr || two_sided == nullptr || direction == nullptr || reverse == nullptr ||
            turned == nullptr) {
          return;
        }
        for (const char* style : {"booklet", "signatures", "cut-stack", "zine"}) {
          for (int choice = 0; choice < 8; ++choice) {
            PdfBookPrintOptions options;
            options.style = kStyles[static_cast<std::size_t>(parts.style->findData(QLatin1String(style)))];
            options.sheets_per_signature = 2;
            options.right_to_left = (choice & 1) != 0;
            options.manual_duplex = (choice & 2) != 0;
            options.turn_backs = (choice & 4) != 0;
            // By hand covers both orders: one with each setting of "Backs print upside down".
            options.reverse_backs = options.manual_duplex && options.turn_backs;
            const bool zine = options.style == BookPrintStyle::MiniZine;
            if (zine && choice > 1) {
              continue;
            }
            parts.style->setCurrentIndex(parts.style->findData(QLatin1String(style)));
            direction->setCurrentIndex(direction->findData(options.right_to_left ? QStringLiteral("rtl")
                                                                                 : QStringLiteral("ltr")));
            two_sided->setCurrentIndex(two_sided->findData(options.manual_duplex));
            turned->setChecked(options.turn_backs);
            reverse->setChecked(options.reverse_backs);
            const QString steps = steps_text(*parts.steps);
            // The printer comes back set to the long edge, a duplex laser's usual default.
            chosen = QPrinter::DuplexLongSide;
            QFile::remove(output);
            std::vector<paper::Face> first_sides;
            QString reload_text;
            if (options.manual_duplex) {
              when_dialog_visible(QStringLiteral("pdfBookPrintReloadMessageBox"), [&](QDialog& shown) {
                first_sides = file_sides(output);
                auto& box = dynamic_cast<QMessageBox&>(shown);
                reload_text = box.informativeText();
                for (auto* button : box.buttons()) {
                  if (box.buttonRole(button) == QMessageBox::AcceptRole) {
                    button->click();
                    return;
                  }
                }
              }, 60000);
            }
            print->click();
            const std::vector<paper::Face> sent = file_sides(output);
            ++books;
            if (zine) {
              (void)check_book(options, kPages, paper::print_one_sided(sent), steps, "printed");
              continue;
            }
            if (!options.manual_duplex) {
              const bool long_edge =
                  patchy::ui::book_printer_duplex(options, true, chosen) == QPrinter::DuplexLongSide;
              CHECK(long_edge == options.turn_backs);
              const auto sheets =
                  paper::print_two_sided(sent, long_edge ? paper::Flip::LongEdge : paper::Flip::ShortEdge);
              (void)check_book(options, kPages, sheets, steps, "printed");
              // "Check sheet 1" names what is on the paper, seen as the step says to hold it.
              const auto name = [](const paper::Face& face) {
                const auto page = paper::read_page(face);
                return page.kind == paper::PageReading::Kind::Blank ? QStringLiteral("a blank page")
                                                                    : QStringLiteral("page %1").arg(page.number);
              };
              const paper::Piece& first = sheets.front();
              CHECK(steps.contains(QStringLiteral("One side shows %1 and %2 side by side.")
                                       .arg(name(paper::left_half(first.up)), name(paper::right_half(first.up)))));
              CHECK(steps.contains(QStringLiteral("Turned over like the page of a book, it shows %1 and %2.")
                                       .arg(name(paper::left_half(first.down)), name(paper::right_half(first.down)))));
              continue;
            }
            // The message that asks for the stack says what the steps say, and it is enough to
            // put the stack back right on every kind of printer.
            CHECK(first_sides.size() == sent.size());
            for (const QString& line : reload_text.split(QLatin1Char('\n'))) {
              CHECK(!line.isEmpty() && steps.contains(line));
            }
            const bool last_first = reload_text.contains(QStringLiteral("The last sheet goes in first."));
            CHECK(last_first != reload_text.contains(QStringLiteral("Sheet 1 goes in first.")));
            const bool same_edge = reload_text.contains(QStringLiteral("goes in first again."));
            CHECK(same_edge != reload_text.contains(QStringLiteral("now goes in last.")));
            int printers = 0;
            for (int kind = 0; kind < 8; ++kind) {
              const paper::HandPrinter printer{(kind & 1) != 0, (kind & 2) != 0, (kind & 4) != 0};
              const auto by_hand = paper::print_by_hand(
                  printer, first_sides, same_edge ? paper::Reload::SameEdgeFirst : paper::Reload::OtherEdgeFirst,
                  [&sent](bool) { return sent; });
              if (by_hand.last_sheet_went_first == last_first) {
                ++printers;
                (void)check_book(options, kPages, by_hand.sheets, steps, "printed, kind " + std::to_string(kind));
              }
            }
            CHECK(printers == 4);
          }
        }
      },
      start, {{QStringLiteral("pdfBookPrint/paper"), QStringLiteral("A4")},
              {QStringLiteral("pdfBookPrint/sheetsPerSignature"), 2},
              {QStringLiteral("pdfBookPrint/dpi"), 150}});
  CHECK(books == 26);
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_book_paper_ui_tests() {
  return {
      {"ui_pdf_book_print_rendered_sides_make_real_books", ui_pdf_book_print_rendered_sides_make_real_books},
      {"ui_pdf_book_print_split_spreads_make_real_books", ui_pdf_book_print_split_spreads_make_real_books},
      {"ui_pdf_book_print_saved_pdf_makes_real_books", ui_pdf_book_print_saved_pdf_makes_real_books},
      {"ui_pdf_book_print_printed_sheets_make_real_books", ui_pdf_book_print_printed_sheets_make_real_books},
  };
}

#else

std::vector<patchy::test::TestCase> pdf_book_paper_ui_tests() {
  return {};
}

#endif
