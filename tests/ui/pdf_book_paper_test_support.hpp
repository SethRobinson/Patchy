#pragma once

// Test pages for the Print as Book tests that put Patchy's sides onto model sheets
// (tests/book_paper_model.hpp): a PDF whose pages can be read back out of a printed side.

#include "book_paper_model.hpp"
#include "import_print_resolution_test_support.hpp"
#include "test_harness.hpp"
#include "ui/pdf_book_print_dialog.hpp"

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QString>

#include <numeric>
#include <string>
#include <vector>

namespace patchy::test::ui::book_paper_support {

namespace paper = patchy::test::paper;

inline std::string pdf_number(double value) { return QString::number(value, 'f', 3).toStdString(); }

// A PDF of test pages 200 x 300 points; two numbers on one page make a 400 point wide spread.
inline QByteArray mark_pdf_bytes(const std::vector<std::vector<int>>& pages) {
  constexpr double kWidth = 200.0;
  constexpr double kHeight = 300.0;
  std::vector<std::string> objects;
  objects.emplace_back("<</Type/Catalog/Pages 2 0 R>>");
  std::string kids;
  for (std::size_t page = 0; page < pages.size(); ++page) {
    kids += std::to_string(3 + 2 * page) + " 0 R ";
  }
  objects.push_back("<</Type/Pages/Kids[" + kids + "]/Count " + std::to_string(pages.size()) + ">>");
  for (std::size_t page = 0; page < pages.size(); ++page) {
    std::string content;
    for (std::size_t half = 0; half < pages[page].size(); ++half) {
      const auto fill = [&content, half](const char* color, const paper::MarkRect& rect) {
        content += std::string(color) + " rg " + pdf_number(kWidth * (static_cast<double>(half) + rect.x)) + " " +
                   pdf_number(kHeight * (1.0 - rect.y - rect.height)) + " " + pdf_number(kWidth * rect.width) + " " +
                   pdf_number(kHeight * rect.height) + " re f\n";
      };
      const double aspect = kHeight / kWidth;
      fill("0 0 1", {0.0, 0.0, 1.0, 1.0});
      fill("1 1 1", paper::mark_panel(aspect));
      for (int row = 0; row < paper::kMarkRows; ++row) {
        for (int column = 0; column < paper::kMarkColumns; ++column) {
          if (paper::mark_is_black(pages[page][half], column, row)) {
            fill("0 0 0", paper::mark_square(aspect, column, row));
          }
        }
      }
    }
    objects.push_back("<</Type/Page/Parent 2 0 R/MediaBox[0 0 " +
                      pdf_number(kWidth * static_cast<double>(pages[page].size())) + " " + pdf_number(kHeight) +
                      "]/Contents " + std::to_string(4 + 2 * page) + " 0 R>>");
    objects.push_back("<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream");
  }
  return import_print_resolution_support::pdf_from_objects(objects);
}

// Pages 1 to `count`, one to a PDF page.
inline std::vector<std::vector<int>> single_pages(int count) {
  std::vector<std::vector<int>> pages;
  for (int page = 1; page <= count; ++page) {
    pages.push_back({page});
  }
  return pages;
}

inline QString write_pdf(const QString& name, const QByteArray& bytes) {
  const QString path = QStringLiteral("test-artifacts/") + name;
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  file.write(bytes);
  return path;
}

inline paper::Face face_from(const QImage& source) {
  const QImage image = source.convertToFormat(QImage::Format_RGB32);
  paper::Face face(image.width(), image.height());
  for (int y = 0; y < image.height(); ++y) {
    const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      face.at(x, y) = line[x] & 0xFFFFFFU;
    }
  }
  return face;
}

inline paper::Promise promise_for(const patchy::ui::PdfBookPrintOptions& options, int pages) {
  paper::Promise promise;
  promise.pages.resize(static_cast<std::size_t>(pages));
  std::iota(promise.pages.begin(), promise.pages.end(), 1);
  promise.right_to_left = options.right_to_left;
  promise.last_page_is_back_cover = options.last_page_is_back_cover;
  return promise;
}

}  // namespace patchy::test::ui::book_paper_support
