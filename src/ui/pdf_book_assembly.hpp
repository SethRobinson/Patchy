#pragma once

#include "core/book_imposition.hpp"
#include "ui/pdf_book_print_dialog.hpp"
#include "ui/pdf_book_step_pictures.hpp"

#include <QString>
#include <QStringList>

#include <vector>

namespace patchy::ui {

// How to make the book from the printed sheets (docs/pdf-book-print.md, "Assembly steps"): one
// action per step, a drawing and a short sentence each. Words, numbers and drawings come from
// the options and the imposition the sheets print from.
struct BookAssemblyStep {
  QString title;  // the action
  QString hint;   // a line or two under it; may be empty, lines parted by '\n'
  // The same step in full words, for screen readers and the tooltip.
  QStringList description;
  BookStepPicture picture;
  friend bool operator==(const BookAssemblyStep&, const BookAssemblyStep&) = default;
};
struct BookAssemblyGuide {
  // The main step in one line (fold it, or cut it and do not fold it), always in view.
  QString action;
  std::vector<BookAssemblyStep> steps;
  QStringList tips;  // "Good to know"
  friend bool operator==(const BookAssemblyGuide&, const BookAssemblyGuide&) = default;
};
// Who prints the sheets: Patchy, or whatever program opens the saved PDF, where Patchy's options
// and questions are not at hand.
enum class BookGuideFor { Printing, SavedPdf };
[[nodiscard]] BookAssemblyGuide book_assembly_guide(const PdfBookPrintOptions& options,
                                                    const BookImposition& imposition,
                                                    const std::vector<BookSourcePage>& source_pages,
                                                    BookGuideFor target = BookGuideFor::Printing);
// Everything the guide says as plain text, one line per step, hint, description and tip.
[[nodiscard]] QString book_assembly_text(const BookAssemblyGuide& guide);

// The style list's names. Fold or cut comes first: sheets made to be cut do not fold into a book.
[[nodiscard]] QString book_style_name(BookPrintStyle style);
// How the stack goes back into the paper tray for the second sides, one sentence each.
[[nodiscard]] QStringList book_reload_details(const PdfBookPrintOptions& options, BookGuideFor target);

}  // namespace patchy::ui
