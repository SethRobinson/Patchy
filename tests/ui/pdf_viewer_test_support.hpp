#pragma once

// PDF fixtures the PDF viewer's test files share (defined in pdf_viewer_tests.cpp, built
// only with Qt PDF).

#include "ui/pdf_book_print_dialog.hpp"
#include "ui/pdf_book_sheet_preview.hpp"
#include "ui/pdf_book_steps_view.hpp"

#include <QByteArray>
#include <QComboBox>
#include <QDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QVariant>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace patchy::test::ui::pdf_viewer_support {

inline constexpr double kTextPageWidth = 300.0;
inline constexpr double kTextPageHeight = 400.0;

// Pages of Helvetica text, one Tj per line (so PDFium sees the line breaks), WinAnsi encoded:
// write a character past ASCII as its octal escape. A page without lines has no text at all.
QByteArray text_pdf_bytes(const std::vector<std::vector<std::string>>& pages, double width = kTextPageWidth,
                          double height = kTextPageHeight, double font_size = 14.0, double left = 30.0,
                          double top_margin = 40.0);

// Five small pages: three lines about a fox, two more, a page that breaks words and a phrase
// across lines ("exam-" / "ple", "a well-" / "known"), a page without text, a last page.
QByteArray find_fixture_pdf_bytes();

// Six US Letter pages of ordinary prose (the desk's pdf-find-sample.pdf).
QByteArray find_sample_pdf_bytes();

// Twelve A5 pages of short stories, each with its own title: three booklet sheets for Print
// as Book (the desk's local-102-harbor-stories.pdf).
QByteArray book_sample_pdf_bytes();

// The parts of the Print as Book dialog its tests use.
struct BookDialog {
  QComboBox* style{nullptr};
  QSpinBox* sheet{nullptr};
  QPushButton* previous{nullptr};
  QPushButton* next{nullptr};
  patchy::ui::BookStepsView* steps{nullptr};
  patchy::ui::BookSheetView* front{nullptr};
  patchy::ui::BookSheetView* back{nullptr};
  [[nodiscard]] bool complete() const {
    return style != nullptr && sheet != nullptr && previous != nullptr && next != nullptr && steps != nullptr &&
           front != nullptr && back != nullptr;
  }
};
BookDialog book_dialog_parts(QDialog& dialog);
// What the step cards say on screen, as a screen reader finds it: each card's name, then its
// lines, then the tips.
QString steps_text(const patchy::ui::BookStepsView& steps);

// Opens Print as Book on `bytes` with a known style and margins, and runs `drive` in it. `saved`
// replaces stored choices. Returns the choices the dialog stored when it closed.
patchy::ui::PdfBookPrintOptions with_book_dialog(const QString& file, const QByteArray& bytes, const QString& style,
                                                 const std::function<void(QDialog&, const BookDialog&)>& drive,
                                                 const patchy::ui::PdfBookPrintStart& start = {},
                                                 const std::vector<std::pair<QString, QVariant>>& saved = {});

}  // namespace patchy::test::ui::pdf_viewer_support
