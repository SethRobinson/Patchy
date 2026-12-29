#include "ui/pdf_book_assembly.hpp"

#include <QObject>
#include <QSizeF>

#include <algorithm>
#include <utility>

namespace patchy::ui {

namespace {

QString page_name(const BookImposition& imposition, const std::vector<BookSourcePage>& source_pages,
                  int book_page) {
  if (book_page < 0 || book_page >= static_cast<int>(imposition.book_pages.size())) {
    return QObject::tr("a blank page");
  }
  const int index = imposition.book_pages[static_cast<std::size_t>(book_page)];
  if (index < 0 || index >= static_cast<int>(source_pages.size())) {
    return QObject::tr("a blank page");
  }
  const BookSourcePage& source = source_pages[static_cast<std::size_t>(index)];
  switch (source.part) {
    case BookPagePart::Left:
      return QObject::tr("the left half of page %1").arg(source.page + 1);
    case BookPagePart::Right:
      return QObject::tr("the right half of page %1").arg(source.page + 1);
    case BookPagePart::Whole:
      break;
  }
  return QObject::tr("page %1").arg(source.page + 1);
}

int slot_page(const std::vector<BookSheetSlot>& side, int column) {
  for (const auto& slot : side) {
    if (slot.column == column && slot.row == 0) {
      return slot.book_page;
    }
  }
  return -1;
}

bool has_halves(const std::vector<BookSourcePage>& source_pages) {
  return std::any_of(source_pages.begin(), source_pages.end(),
                     [](const BookSourcePage& page) { return page.part != BookPagePart::Whole; });
}

// One side's cells for a drawing: the PDF's page numbers, or, when book pages are halves of PDF
// pages, their places in the book.
std::vector<BookPictureCell> picture_cells(const std::vector<BookSheetSlot>& side, const BookImposition& imposition,
                                           const std::vector<BookSourcePage>& source_pages, bool halves) {
  std::vector<BookPictureCell> cells;
  if (side.empty()) {
    return cells;
  }
  cells.resize(static_cast<std::size_t>(std::max(1, imposition.columns) * std::max(1, imposition.rows)));
  for (const BookSheetSlot& slot : side) {
    BookPictureCell& cell = cells[static_cast<std::size_t>(slot.row * imposition.columns + slot.column)];
    cell.upside_down = slot.upside_down;
    const int index = slot.book_page < 0 ? -1 : imposition.book_pages[static_cast<std::size_t>(slot.book_page)];
    if (index >= 0) {
      cell.number =
          QString::number(halves ? slot.book_page + 1 : source_pages[static_cast<std::size_t>(index)].page + 1);
    }
  }
  return cells;
}

BookPictureSheet picture_sheet(int number, const BookImposition& imposition,
                               const std::vector<BookSourcePage>& source_pages, bool halves) {
  const BookSheet& sheet = imposition.sheets[static_cast<std::size_t>(number)];
  BookPictureSheet drawn;
  drawn.number = number;
  drawn.front = picture_cells(sheet.front, imposition, source_pages, halves);
  drawn.back = picture_cells(sheet.back, imposition, source_pages, halves);
  int first_page = -1;
  for (const BookSheetSlot& slot : sheet.front) {
    const int cell = slot.row * imposition.columns + slot.column;
    if (slot.book_page == 0) {
      drawn.cover_cell = cell;
    }
    if (slot.book_page >= 0 && (first_page < 0 || slot.book_page < first_page)) {
      first_page = slot.book_page;
      drawn.first_page_cell = cell;
    }
  }
  return drawn;
}

// The first, the second and the last of `count`.
std::vector<int> shown_of(int count) {
  std::vector<int> shown;
  for (const int index : {0, 1, count - 1}) {
    if (index < count && (shown.empty() || index > shown.back())) {
      shown.push_back(index);
    }
  }
  return shown;
}

QString fold_side(bool right_to_left) {
  return right_to_left ? QObject::tr("With the front cover facing you, the fold is on the right.")
                       : QObject::tr("With the front cover facing you, the fold is on the left.");
}

QString main_action(BookPrintStyle style) {
  switch (style) {
    case BookPrintStyle::Signatures:
      return QObject::tr("Fold each group of sheets in half. Do not cut them.");
    case BookPrintStyle::CutAndStack:
      return QObject::tr("Cut the stack in half. Do not fold it.");
    case BookPrintStyle::MiniZine:
      return QObject::tr("Fold each sheet into eight panels, with one cut in the middle.");
    case BookPrintStyle::Booklet:
      break;
  }
  return QObject::tr("Fold the whole stack in half. Do not cut it.");
}

// Builds one guide: the options, what they print, and the drawings' common facts.
class GuideBuilder {
public:
  GuideBuilder(const PdfBookPrintOptions& options, const BookImposition& imposition,
               const std::vector<BookSourcePage>& source_pages, BookGuideFor target)
      : options_(options),
        imposition_(imposition),
        source_pages_(source_pages),
        saved_pdf_(target == BookGuideFor::SavedPdf),
        halves_(has_halves(source_pages)),
        sheets_(static_cast<int>(imposition.sheets.size())) {}

  BookAssemblyGuide build() {
    if (sheets_ == 0) {
      return std::move(guide_);
    }
    guide_.action = main_action(options_.style);
    if (!imposition_.two_sided) {
      print_one_sided();
    } else if (options_.manual_duplex) {
      print_by_hand();
      check_sheet();
    } else {
      print_two_sided();
      check_sheet();
    }
    switch (options_.style) {
      case BookPrintStyle::Booklet:
        booklet();
        break;
      case BookPrintStyle::Signatures:
        sewn_book();
        break;
      case BookPrintStyle::CutAndStack:
        cut_and_stack();
        break;
      case BookPrintStyle::MiniZine:
        mini_zine();
        break;
    }
    if (halves_) {
      guide_.tips << QObject::tr("The numbers in the pictures are places in the book, with the front cover as 1.");
    }
    if (imposition_.blank_pages > 0) {
      guide_.tips << QObject::tr("%n blank page(s) were added to fill the last sheet.", nullptr,
                                 imposition_.blank_pages);
    }
    return std::move(guide_);
  }

private:
  // A drawing of these sheets.
  [[nodiscard]] BookStepPicture picture(BookStepScene scene, const std::vector<int>& sheets) const {
    BookStepPicture drawn;
    drawn.scene = scene;
    drawn.columns = std::max(1, imposition_.columns);
    drawn.rows = std::max(1, imposition_.rows);
    const QSizeF sheet = book_sheet_points(options_);
    drawn.sheet_aspect = sheet.width() / std::max(1.0, sheet.height());
    drawn.bound_right = book_binding_edge(0, options_.right_to_left) == BookBindingEdge::Right;
    drawn.stapled = options_.style == BookPrintStyle::Booklet;
    drawn.marks = options_.marks;
    drawn.sheet_count = sheets_;
    drawn.group_count = std::max(1, imposition_.signatures);
    for (const int sheet_number : sheets) {
      drawn.sheets.push_back(picture_sheet(sheet_number, imposition_, source_pages_, halves_));
    }
    return drawn;
  }

  // A drawing of the groups: the outer sheet of each one shown.
  [[nodiscard]] BookStepPicture group_picture(BookStepScene scene) const {
    std::vector<int> outer;
    for (int sheet = 0; sheet < sheets_; ++sheet) {
      if (imposition_.sheets[static_cast<std::size_t>(sheet)].sheet_in_signature == 0) {
        outer.push_back(sheet);
      }
    }
    std::vector<int> shown;
    std::vector<int> sizes;
    for (const int group : shown_of(static_cast<int>(outer.size()))) {
      shown.push_back(outer[static_cast<std::size_t>(group)]);
      sizes.push_back(imposition_.sheets[static_cast<std::size_t>(shown.back())].signature_sheets);
    }
    BookStepPicture drawn = picture(scene, shown);
    drawn.group_sheets = std::move(sizes);
    return drawn;
  }

  void add(QString title, QString hint, QStringList description, BookStepPicture picture) {
    guide_.steps.push_back({std::move(title), std::move(hint), std::move(description), std::move(picture)});
  }

  void print_one_sided() {
    add(QObject::tr("Print %n sheet(s) on one side only", nullptr, sheets_),
        saved_pdf_ ? QObject::tr("Print pages 1 to %1 of this PDF at actual size.").arg(sheets_) : QString(), {},
        picture(BookStepScene::PrintOneSided, {0}));
  }

  void print_two_sided() {
    QString hint;
    if (saved_pdf_) {
      // The program that prints the file decides how the paper turns, and most turn it over
      // the long edge unless told otherwise.
      hint = (options_.turn_backs
                  ? QObject::tr("Print pages 1 to %1 of this PDF at actual size, on both sides, flipped on the long edge.")
                  : QObject::tr("Print pages 1 to %1 of this PDF at actual size, on both sides, flipped on the short edge."))
                 .arg(2 * sheets_);
    } else {
      hint = options_.turn_backs
                 ? QObject::tr("\"Backs print upside down\" is on, so every second side prints turned round.")
                 : QObject::tr("Patchy asks the printer to flip on the short edge, whatever the print window shows.");
      guide_.tips << QObject::tr("Does your printer print one side only? Set \"Two-sided printing\" to \"By hand\".");
    }
    add(QObject::tr("Print %n sheet(s) on both sides", nullptr, sheets_), hint, {},
        picture(BookStepScene::PrintTwoSided, {0}));
  }

  void print_by_hand() {
    const QStringList reload = book_reload_details(options_, saved_pdf_ ? BookGuideFor::SavedPdf
                                                                        : BookGuideFor::Printing);
    const QString edge = QObject::tr("Remember which edge goes into the printer first.");
    const QString title = QObject::tr("Print %n sheet(s), one side at a time", nullptr, sheets_);
    BookStepPicture back_in = picture(BookStepScene::ReloadStack, shown_of(sheets_));
    back_in.last_sheet_first = options_.reverse_backs && !saved_pdf_;
    back_in.same_edge_first = options_.turn_backs;
    if (saved_pdf_) {
      add(title,
          QObject::tr("First print the odd pages of this PDF, 1 to %1, at actual size: the first sides.")
                  .arg(2 * sheets_ - 1) +
              QLatin1Char('\n') + edge,
          {}, picture(BookStepScene::PrintFirstSides, {0}));
      add(QObject::tr("Put the stack back in the paper tray and print the even pages, 2 to %1.").arg(2 * sheets_),
          reload.join(QLatin1Char('\n')), {}, std::move(back_in));
    } else {
      add(title, edge,
          {QObject::tr("Patchy prints the first side of every sheet, then asks you to put the stack back in the "
                       "paper tray.")},
          picture(BookStepScene::PrintFirstSides, {0}));
      add(QObject::tr("Put the stack back in the paper tray"), reload.join(QLatin1Char('\n')), {},
          std::move(back_in));
    }
    if (sheets_ > 1) {
      guide_.tips
          << (saved_pdf_ ? QObject::tr("Does the last sheet go in first? Print the even pages in reverse order.")
              : options_.reverse_backs
                  ? QObject::tr("Does sheet 1 go in first? Turn off \"Print the second sides last sheet first\".")
                  : QObject::tr("Does the last sheet go in first? Turn on \"Print the second sides last sheet first\"."))
          << QObject::tr("Try two sheets first. One sheet alone cannot show a wrong order.");
      if (!saved_pdf_) {
        guide_.tips << QObject::tr("Wrong pages on the second side? Change \"Print the second sides last sheet "
                                   "first\" and print again.");
      }
    }
  }

  void check_sheet() {
    const auto& first = imposition_.sheets.front();
    QString upside_down;
    if (saved_pdf_) {
      upside_down = options_.manual_duplex
                        ? QObject::tr("Second side upside down? Put the stack in the other way round and print again.")
                        : QObject::tr("Second side upside down? Print again, flipped on the other edge.");
    } else {
      upside_down = options_.turn_backs
                        ? QObject::tr("Second side upside down? Turn off \"Backs print upside down\" and print again.")
                        : QObject::tr("Second side upside down? Turn on \"Backs print upside down\" and print again.");
    }
    add(QObject::tr("Check sheet 1"), upside_down,
        {QObject::tr("One side shows %1 and %2 side by side.")
             .arg(page_name(imposition_, source_pages_, slot_page(first.front, 0)),
                  page_name(imposition_, source_pages_, slot_page(first.front, 1))),
         QObject::tr("Turned over like the page of a book, it shows %1 and %2.")
             .arg(page_name(imposition_, source_pages_, slot_page(first.back, 0)),
                  page_name(imposition_, source_pages_, slot_page(first.back, 1)))},
        picture(BookStepScene::CheckSheet, {0}));
  }

  void stack_sheets() {
    if (sheets_ < 2) {
      return;
    }
    add(QObject::tr("Stack the sheets, sheet 1 on top"),
        QObject::tr("Every sheet the same way round, front cover side facing up."),
        {QObject::tr("Sheet 1, the one with the front cover, on top, then sheet 2, and so on."),
         QObject::tr("Tap the edges square.")},
        picture(BookStepScene::StackSheets, shown_of(sheets_)));
  }

  void booklet() {
    stack_sheets();
    add(QObject::tr("Staple along the centre line"),
        options_.marks ? QObject::tr("The marks at the top and bottom edges show the centre line.") : QString(),
        {QObject::tr("Use a long-reach stapler and staple from the top: two staples, a quarter of the way in from "
                     "the top and bottom edges (three for a tall book).")},
        picture(BookStepScene::StapleSheets, {0}));
    guide_.tips << QObject::tr("No long-reach stapler? Fold first, then open the booklet face down on thick "
                               "cardboard, staple through the fold into the cardboard, pull it free and press the "
                               "staple legs flat. Needle and thread through three holes in the fold work too.");
    add(QObject::tr("Fold in half, front cover outside"), fold_side(options_.right_to_left),
        {QObject::tr("Fold the whole stack at once along the staples, front cover outside."),
         QObject::tr("Crease firmly with a ruler or the back of a spoon.")},
        picture(BookStepScene::FoldSheets, {0}));
    if (sheets_ > 1) {
      add(QObject::tr("Trim (optional)"),
          QObject::tr("The inner pages stick out a little at the open edge. Trim it straight with a ruler and "
                      "craft knife."),
          {}, picture(BookStepScene::TrimOpenEdge, {0}));
    }
    guide_.tips << QObject::tr("A booklet folds well up to about 12 sheets (48 pages) of ordinary paper. For a "
                               "thicker book, choose \"%1\".")
                       .arg(book_style_name(BookPrintStyle::Signatures));
  }

  void sewn_book() {
    const int groups = std::max(1, imposition_.signatures);
    if (groups > 1) {
      const int per_group = std::clamp(options_.sheets_per_signature, 1, 16);
      QString hint = QObject::tr("Make %n signature(s) of %1 sheet(s) each, in the order they printed.", nullptr,
                                 groups)
                         .arg(per_group);
      if (sheets_ % per_group != 0) {
        hint += QLatin1Char('\n') + QObject::tr("The last one may have fewer sheets.");
      }
      add(QObject::tr("Split the stack into groups (signatures)"), hint, {}, group_picture(BookStepScene::SplitGroups));
      add(QObject::tr("Fold each signature"),
          QObject::tr("Fold it in half with its first page outside, and crease it."),
          {QObject::tr("Its first sheet on top, the side with its first page facing up.")},
          picture(BookStepScene::FoldSheets, {0}));
      QString order = QObject::tr("Signature 1 on top when the book lies front cover up.");
      if (options_.marks) {
        order += QLatin1Char('\n') + QObject::tr("The black marks on the folds step down evenly.");
        guide_.tips << QObject::tr("From the second signature on, each fold has a black mark one step lower than the "
                                   "last. A mark out of line means a signature is out of order.");
      }
      add(QObject::tr("Stack the signatures"), order, {QObject::tr("In order, folds together.")},
          group_picture(BookStepScene::StackGroups));
    } else {
      stack_sheets();
      add(QObject::tr("Fold in half, front cover outside"), fold_side(options_.right_to_left),
          {QObject::tr("Crease firmly with a ruler or the back of a spoon.")},
          picture(BookStepScene::FoldSheets, {0}));
    }
    add(QObject::tr("Sew or glue the folds together"), fold_side(options_.right_to_left), {},
        group_picture(BookStepScene::BindGroups));
    guide_.tips << QObject::tr("Sew: stitch each signature through its fold to its neighbours.")
                << QObject::tr("Or glue: clamp the stack between two boards with the folds sticking out a little, "
                               "brush white glue (PVA) on the spine, and glue a cover around it once it is dry.");
    add(QObject::tr("Trim (optional)"), QObject::tr("Trim the open edge straight with a ruler and craft knife."), {},
        picture(BookStepScene::TrimOpenEdge, {0}));
  }

  void cut_and_stack() {
    stack_sheets();
    const QString tools = QObject::tr("Down the middle, with a paper trimmer or a ruler and craft knife.");
    add(main_action(BookPrintStyle::CutAndStack),
        options_.marks ? QObject::tr("The marks at the top and bottom edges show the line.") : tools,
        {QObject::tr("Do not fold the sheets: these pages only read in order once they are cut."), tools},
        picture(BookStepScene::CutStack, {0}));
    const auto& first = imposition_.sheets.front();
    add(QObject::tr("Put the right-hand pile under the left-hand pile"), QObject::tr("Do not turn either pile over."),
        {QObject::tr("The left-hand pile starts with %1, the right-hand pile with %2.")
             .arg(page_name(imposition_, source_pages_, slot_page(first.front, 0)),
                  page_name(imposition_, source_pages_, slot_page(first.front, 1)))},
        picture(BookStepScene::JoinPiles, {0}));
    add(options_.right_to_left ? QObject::tr("Bind along the right edge") : QObject::tr("Bind along the left edge"),
        QObject::tr("With glue, a comb, or staples close to the edge."), {},
        picture(BookStepScene::BindLeaves, {0}));
    guide_.tips << QObject::tr("Glue: clamp the stack and brush two coats of white glue (PVA) on that edge.")
                << QObject::tr("For comb binding or staples, set a spine margin of at least 10 mm.");
  }

  void mini_zine() {
    add(QObject::tr("Crease eight panels"), QObject::tr("Fold on every line, then unfold."),
        {QObject::tr("Fold in half from top edge to bottom edge, crease, and unfold."),
         QObject::tr("Fold in half from side to side, crease, and unfold."),
         QObject::tr("Fold each side in to the middle crease, crease, and unfold.")},
        picture(BookStepScene::CreaseZine, {0}));
    add(QObject::tr("Cut the middle"), QObject::tr("Fold side to side. Cut from the fold to the first crease."),
        {QObject::tr("Fold in half from side to side again."),
         QObject::tr("From the folded edge, cut along the middle crease through the two middle panels only (the "
                     "printed line shows the cut).")},
        picture(BookStepScene::CutZine, {0}));
    add(QObject::tr("Open it into a cross"),
        QObject::tr("Fold lengthwise, printing outside. Push the ends together."),
        {QObject::tr("Unfold, then fold in half from top edge to bottom edge, printing outside."),
         QObject::tr("Push the two ends toward each other: the cut opens into a diamond, then a cross.")},
        picture(BookStepScene::CrossZine, {0}));
    add(QObject::tr("Fold the book"), fold_side(options_.right_to_left),
        {QObject::tr("Fold the four flaps together, front cover outside, and crease the spine.")},
        picture(BookStepScene::FoldZine, {0}));
    if (sheets_ > 1) {
      guide_.tips << QObject::tr("Each sheet makes its own eight-page zine: pages 1 to 8, 9 to 16, and so on.");
    }
  }

  const PdfBookPrintOptions& options_;
  const BookImposition& imposition_;
  const std::vector<BookSourcePage>& source_pages_;
  bool saved_pdf_;
  bool halves_;
  int sheets_;
  BookAssemblyGuide guide_;
};

}  // namespace

QString book_style_name(BookPrintStyle style) {
  switch (style) {
    case BookPrintStyle::Signatures:
      return QObject::tr("Fold in groups and sew (longer books)");
    case BookPrintStyle::CutAndStack:
      return QObject::tr("Cut in half and stack (no folding)");
    case BookPrintStyle::MiniZine:
      return QObject::tr("Fold and cut mini zine (8 pages, one sheet)");
    case BookPrintStyle::Booklet:
      break;
  }
  return QObject::tr("Fold and staple booklet");
}

// The order and the edge are what the sides are made for; which side of the tray prints differs
// per printer, so that stays with the reader.
QStringList book_reload_details(const PdfBookPrintOptions& options, BookGuideFor target) {
  // A saved PDF holds its sides in order, whatever the option says.
  const bool last_first = options.reverse_backs && target == BookGuideFor::Printing;
  return {QObject::tr("Keep the stack in order, with the blank sides where the printer prints."),
          last_first ? QObject::tr("The last sheet goes in first.") : QObject::tr("Sheet 1 goes in first."),
          options.turn_backs ? QObject::tr("The edge that went into the printer first goes in first again.")
                             : QObject::tr("The edge that went into the printer first now goes in last.")};
}

BookAssemblyGuide book_assembly_guide(const PdfBookPrintOptions& options, const BookImposition& imposition,
                                      const std::vector<BookSourcePage>& source_pages, BookGuideFor target) {
  return GuideBuilder(options, imposition, source_pages, target).build();
}

QString book_assembly_text(const BookAssemblyGuide& guide) {
  QStringList lines;
  for (std::size_t index = 0; index < guide.steps.size(); ++index) {
    const BookAssemblyStep& step = guide.steps[index];
    lines << QStringLiteral("%1. %2").arg(index + 1).arg(step.title);
    for (const QString& line : step.hint.split(QLatin1Char('\n'), Qt::SkipEmptyParts) + step.description) {
      lines << QStringLiteral("   - ") + line;
    }
  }
  for (const QString& tip : guide.tips) {
    lines << QStringLiteral("- ") + tip;
  }
  return lines.join(QLatin1Char('\n'));
}

}  // namespace patchy::ui
