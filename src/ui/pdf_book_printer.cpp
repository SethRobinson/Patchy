#include "ui/pdf_book_printer.hpp"

#include "ui/dialog_utils.hpp"

#include <QMessageBox>
#include <QObject>
#include <QPageLayout>
#include <QPrinterInfo>
#include <QPushButton>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <vector>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winspool.h>
#endif

namespace patchy::ui {

namespace {

// The same sheet whatever the driver calls it and whichever way round it lists it. Drivers
// round their sizes, so a millimetre either way is the same paper.
bool same_sheet(const QPageSize& a, const QPageSize& b) {
  constexpr double kTolerancePoints = 3.0;
  const QSizeF first = a.size(QPageSize::Point);
  const QSizeF second = b.size(QPageSize::Point);
  const auto close = [](double x, double y) { return std::abs(x - y) <= kTolerancePoints; };
  return close(std::min(first.width(), first.height()), std::min(second.width(), second.height())) &&
         close(std::max(first.width(), first.height()), std::max(second.width(), second.height()));
}

bool prints_no_paper(const QPrinterInfo& info) {
#if defined(Q_OS_WIN)
  // The driver's own category: a file, another program or a fax line instead of paper.
  std::wstring name = info.printerName().toStdWString();
  HANDLE printer = nullptr;
  if (OpenPrinterW(name.data(), &printer, nullptr) == FALSE) {
    return false;
  }
  DWORD needed = 0;
  GetPrinterDriverW(printer, nullptr, 8, nullptr, 0, &needed);
  // DRIVER_INFO_8W elements, so the buffer is aligned for the structure at its start.
  std::vector<DRIVER_INFO_8W> buffer(needed / sizeof(DRIVER_INFO_8W) + 1);
  const DWORD size = static_cast<DWORD>(buffer.size() * sizeof(DRIVER_INFO_8W));
  const bool read =
      needed > 0 && GetPrinterDriverW(printer, nullptr, 8, reinterpret_cast<LPBYTE>(buffer.data()), size, &needed) != FALSE;
  ClosePrinter(printer);
  constexpr DWORD kNoPaper =
      PRINTER_DRIVER_CATEGORY_FAX | PRINTER_DRIVER_CATEGORY_FILE | PRINTER_DRIVER_CATEGORY_VIRTUAL;
  return read && (buffer.front().dwPrinterDriverAttributes & kNoPaper) != 0;
#else
  // CUPS has no such category; this is the model its PDF queue gives itself.
  return info.makeAndModel().contains(QLatin1String("CUPS-PDF"), Qt::CaseInsensitive);
#endif
}

QList<QPrinter::DuplexMode> listed_duplex_modes(const QPrinterInfo& info) {
#if defined(Q_OS_WIN)
  // Asked directly: Qt reads "no answer" (a printer that is switched off, say) as one-sided,
  // and remembers it for as long as Patchy runs.
  const std::wstring name = info.printerName().toStdWString();
  const int answer = static_cast<int>(DeviceCapabilitiesW(name.c_str(), nullptr, DC_DUPLEX, nullptr, nullptr));
  if (answer < 0) {
    return {};
  }
  if (answer == 0) {
    return {QPrinter::DuplexNone};
  }
  return {QPrinter::DuplexNone, QPrinter::DuplexAuto, QPrinter::DuplexLongSide, QPrinter::DuplexShortSide};
#else
  return info.supportedDuplexModes();
#endif
}

}  // namespace

BookPrinterFacts read_book_printer_facts(const QPrinter& printer) {
  BookPrinterFacts facts;
  facts.name = printer.printerName();
  if (printer.outputFormat() == QPrinter::PdfFormat ||
      printer.outputFileName().endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
    facts.no_paper = true;
    return facts;
  }
  const QPrinterInfo info(printer);
  if (info.isNull()) {
    return facts;
  }
  facts.no_paper = prints_no_paper(info);
  facts.duplex_modes = listed_duplex_modes(info);
  facts.page_sizes = info.supportedPageSizes();
  return facts;
}

BookPrinterProblems check_book_printer(const BookPrinterFacts& facts, const PdfBookPrintOptions& options,
                                       bool two_sided_book) {
  BookPrinterProblems problems;
  // A driver that lists no sheet size did not answer, so its "one-sided" is no answer either
  // (Qt gives one-sided for both): warn about nothing.
  if (facts.no_paper || facts.page_sizes.isEmpty()) {
    return problems;
  }
  problems.one_sided = two_sided_book && !options.manual_duplex && !facts.duplex_modes.isEmpty() &&
                       std::all_of(facts.duplex_modes.begin(), facts.duplex_modes.end(),
                                   [](QPrinter::DuplexMode mode) { return mode == QPrinter::DuplexNone; });
  const QPageSize sheet(options.paper);
  problems.paper_not_listed = std::none_of(facts.page_sizes.begin(), facts.page_sizes.end(),
                                           [&sheet](const QPageSize& size) { return same_sheet(size, sheet); });
  return problems;
}

QPrinter::DuplexMode book_printer_duplex(const PdfBookPrintOptions& options, bool two_sided_book,
                                         QPrinter::DuplexMode chosen) {
  if (!two_sided_book || options.manual_duplex) {
    return QPrinter::DuplexNone;
  }
  // "Backs print upside down" already turns the backs for a long-edge flip, so that setting
  // stays; correcting it as well would turn them twice.
  if (options.turn_backs && chosen == QPrinter::DuplexLongSide) {
    return QPrinter::DuplexLongSide;
  }
  return QPrinter::DuplexShortSide;
}

void apply_book_printer_settings(QPrinter& printer, const PdfBookPrintOptions& options, bool two_sided_book) {
  // Picking another printer in the Windows dialog, or even picking the same one again, loads
  // that printer's own defaults: often Letter and the long edge. The sheets are made for one
  // size, always landscape, and turn on the short edge.
  const QPageSize sheet(options.paper);
  if (!same_sheet(printer.pageLayout().pageSize(), sheet)) {
    printer.setPageSize(sheet);
  }
  printer.setPageOrientation(QPageLayout::Landscape);
  const QPrinter::DuplexMode duplex = book_printer_duplex(options, two_sided_book, printer.duplex());
  if (printer.duplex() != duplex) {
    printer.setDuplex(duplex);
  }
}

BookPrinterAnswer ask_about_book_printer(QWidget* parent, const BookPrinterFacts& facts,
                                         const PdfBookPrintOptions& options, const BookPrinterProblems& problems) {
  QStringList text;
  QStringList advice;
  if (problems.paper_not_listed) {
    text << QObject::tr("%1 does not list %2 as a sheet size.").arg(facts.name, QPageSize::name(options.paper));
    advice << QObject::tr("The printer may shrink the sheets, cut them off or wait for paper.");
  }
  if (problems.one_sided) {
    text << QObject::tr("%1 reports that it cannot print on both sides by itself.").arg(facts.name);
    advice << QObject::tr("Print by Hand prints the first side of every sheet, then asks you to reload the stack for "
                          "the second sides. If you print anyway, each side may come out on a sheet of its own.");
  }
  QMessageBox box(QMessageBox::Warning, QObject::tr("Print as Book"), text.join(QLatin1Char('\n')),
                  QMessageBox::NoButton, parent);
  box.setObjectName(QStringLiteral("pdfBookPrintPrinterMessageBox"));
  box.setTextFormat(Qt::PlainText);
  box.setInformativeText(advice.join(QStringLiteral("\n\n")));
  QPushButton* by_hand = nullptr;
  if (problems.one_sided) {
    by_hand = box.addButton(QObject::tr("Print by Hand"), QMessageBox::AcceptRole);
    by_hand->setObjectName(QStringLiteral("pdfBookPrintByHandButton"));
  }
  auto* anyway = box.addButton(QObject::tr("Print Anyway"), QMessageBox::AcceptRole);
  anyway->setObjectName(QStringLiteral("pdfBookPrintAnywayButton"));
  auto* cancel = box.addButton(QMessageBox::Cancel);
  box.setEscapeButton(cancel);
  box.setDefaultButton(by_hand != nullptr ? by_hand : cancel);
  exec_dialog(box);
  if (by_hand != nullptr && box.clickedButton() == by_hand) {
    return BookPrinterAnswer::PrintByHand;
  }
  return box.clickedButton() == anyway ? BookPrinterAnswer::Print : BookPrinterAnswer::Cancel;
}

}  // namespace patchy::ui
