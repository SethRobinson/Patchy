#pragma once

#include "ui/pdf_book_print_dialog.hpp"

#include <QList>
#include <QPageSize>
#include <QPrinter>
#include <QString>

class QWidget;

namespace patchy::ui {

// The printer picked in the system print dialog of Print as Book: what its driver says about
// itself, what to ask before any sheet is sent, and the settings the dialog may have replaced
// (docs/pdf-book-print.md, "The printer check"). Built only with Qt PDF.

// What the printer reports, as plain data.
struct BookPrinterFacts {
  QString name;
  // It writes a file or feeds a program (a PDF or OneNote queue, a fax), so no sheet is turned.
  bool no_paper{false};
  // As the driver lists them. An empty list means the driver said nothing.
  QList<QPrinter::DuplexMode> duplex_modes;
  QList<QPageSize> page_sizes;
};
[[nodiscard]] BookPrinterFacts read_book_printer_facts(const QPrinter& printer);

struct BookPrinterProblems {
  bool one_sided{false};         // automatic two-sided printing on a printer that has none
  bool paper_not_listed{false};  // the chosen sheet is not one of its sizes
  [[nodiscard]] bool any() const { return one_sided || paper_not_listed; }
  friend bool operator==(const BookPrinterProblems&, const BookPrinterProblems&) = default;
};
// `two_sided_book`: the style prints backs (BookImposition::two_sided).
[[nodiscard]] BookPrinterProblems check_book_printer(const BookPrinterFacts& facts, const PdfBookPrintOptions& options,
                                                     bool two_sided_book);

// The two-sided setting the job needs, given the one the print dialog came back with.
[[nodiscard]] QPrinter::DuplexMode book_printer_duplex(const PdfBookPrintOptions& options, bool two_sided_book,
                                                       QPrinter::DuplexMode chosen);
// Puts back the sheet, landscape and the two-sided setting after the print dialog.
void apply_book_printer_settings(QPrinter& printer, const PdfBookPrintOptions& options, bool two_sided_book);

enum class BookPrinterAnswer { Print, PrintByHand, Cancel };
// One message for whatever `problems` holds.
[[nodiscard]] BookPrinterAnswer ask_about_book_printer(QWidget* parent, const BookPrinterFacts& facts,
                                                       const PdfBookPrintOptions& options,
                                                       const BookPrinterProblems& problems);

}  // namespace patchy::ui
