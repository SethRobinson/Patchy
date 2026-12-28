#pragma once

#include "core/book_imposition.hpp"
#include "ui/pdf_book_print_dialog.hpp"
#include "ui/zoomable_image_preview.hpp"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QRectF>
#include <QSizeF>
#include <QTimer>

#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <utility>
#include <vector>

class QPdfDocument;

namespace patchy::ui {

// One side of a printed sheet in Print as Book (docs/pdf-book-print.md, "Preview"): fit by
// default, the shared preview's wheel zoom, drag pan and double-click. 100% is the sheet's
// real size at the screen's logical DPI, as in the PDF viewer. It draws what
// BookSheetPreviews hands it over white paper and renders nothing itself.
//
// Properties for tests: `bookPreviewSheet` (the 1-based sheet drawn, 0 for blank paper) and
// `bookPreviewReady` (true when the picture is the wanted sheet, sharp at the current zoom).
class BookSheetView final : public ZoomableImagePreview {
public:
  explicit BookSheetView(QWidget* parent = nullptr);

  // The landscape sheet in points. A new size goes back to fit and blank paper.
  void set_sheet_points(QSizeF points);
  // Pixels per logical pixel (the screen's scale included) the whole side needs when it fits,
  // or less when zoomed out past that; and what the current zoom needs.
  [[nodiscard]] double whole_factor() const;
  [[nodiscard]] double current_factor() const;
  // The widget's own size in screen pixels: what bounds a zoomed side's sharp part.
  [[nodiscard]] double window_pixels() const;
  [[nodiscard]] QSize sheet_size() const { return logical_size(); }

  void show_whole(QImage image);
  // A sharper part of the side at `rect` (logical pixels), over the whole one.
  void show_detail(QImage image, QRectF rect);
  void clear_detail() { show_detail({}, {}); }
  // Blank paper: nothing rendered for the wanted sheet yet.
  void clear();
  [[nodiscard]] const QImage& whole_image() const noexcept { return whole_; }
  [[nodiscard]] const QImage& detail_image() const noexcept { return detail_; }

protected:
  bool event(QEvent* event) override;
  void paint_content(QPainter& painter, const QRectF& image_rect) override;

private:
  QImage whole_;
  QImage detail_;
  QRectF detail_rect_;
};

// Renders what the dialog's two views show, on one worker (PDFium works behind one lock): the
// wanted sheet's two sides first, then the sharp visible part of a zoomed side, then the
// sheets before and after, so flipping shows them at once. Every result carries the sheet and
// the options it was made for; one that no longer matches is dropped.
class BookSheetPreviews final : public QObject {
public:
  // The document and the views must outlive this object. The destructor waits for the render
  // in flight.
  BookSheetPreviews(QPdfDocument& document, BookSheetView& front, BookSheetView& back);
  ~BookSheetPreviews() override;

  // New options, and the sheet (0-based) to show. Options that change no picture (resolution,
  // duplex handling) keep what is rendered.
  void set_book(const PdfBookPrintOptions& options, BookImposition imposition,
                std::vector<BookSourcePage> source_pages, int sheet);
  void set_sheet(int sheet);

private:
  struct Book {
    PdfBookPrintOptions options;
    BookImposition imposition;
    std::vector<BookSourcePage> source_pages;
  };
  struct Request {
    std::shared_ptr<const Book> book;
    std::uint64_t arrangement{0};  // which pages sit where; changes with every new one
    int sheet{0};
    bool back{false};
    double factor{1.0};  // pixels per logical pixel
    double dpi{96.0};
    QRect area;  // pixels of the whole side at `factor`; empty for all of it
  };
  struct Whole {
    QImage image;  // null after a failed render: blank paper, not retried
    double factor{0.0};
  };
  struct Detail {
    std::shared_ptr<const Book> book;
    int sheet{-1};
    double factor{0.0};
    QRect area;
  };
  using SideKey = std::pair<int, bool>;  // sheet, back

  [[nodiscard]] BookSheetView& view(bool back) const { return back ? back_ : front_; }
  [[nodiscard]] double dpi_for(const BookSheetView& view, double factor) const;
  void schedule();
  void show_sheet();
  void update_wanted();
  void pump();
  void on_rendered(const Request& request, const QImage& image);
  void publish(bool back, bool ready);

  QPdfDocument& document_;
  BookSheetView& front_;
  BookSheetView& back_;
  std::shared_ptr<const Book> book_;
  std::uint64_t arrangement_{0};
  int sheet_{0};
  std::map<SideKey, Whole> wholes_;
  Detail details_[2];
  std::vector<Request> wanted_;
  QTimer timer_;
  std::future<void> in_flight_;
  bool busy_{false};
};

}  // namespace patchy::ui
