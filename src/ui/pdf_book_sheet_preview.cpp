#include "ui/pdf_book_sheet_preview.hpp"

#include "ui/background_workers.hpp"
#include "ui/theme_palette.hpp"

#include <QEvent>
#include <QPainter>
#include <QPdfDocument>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace patchy::ui {

namespace {

// A run of wheel steps or a pan asks for its sharp picture at most this often.
constexpr int kViewRenderDelayMs = 30;
// The most pixels one render makes, whatever the zoom and the screen: 64 MB of RGB32.
constexpr double kMaxRenderPixels = 16.0 * 1024.0 * 1024.0;

[[nodiscard]] bool same_factor(double a, double b) {
  return std::abs(a - b) <= 1e-9 * std::max(a, b);
}

// The options as far as the picture of a sheet goes. The preview shows the second side the
// way it reads once the sheet is turned over, never the upside-down print a long-edge
// printer needs, so that choice is not part of it either.
[[nodiscard]] PdfBookPrintOptions picture_options(PdfBookPrintOptions options) {
  const PdfBookPrintOptions defaults;
  options.turn_backs = false;
  options.manual_duplex = defaults.manual_duplex;
  options.reverse_backs = defaults.reverse_backs;
  options.dpi = defaults.dpi;
  options.steps_page = defaults.steps_page;
  options.quality_id = defaults.quality_id;
  return options;
}

// The options that decide which pages sit on which sheet, and the sheet's size.
[[nodiscard]] PdfBookPrintOptions arrangement_options(PdfBookPrintOptions options) {
  const PdfBookPrintOptions defaults;
  options = picture_options(std::move(options));
  options.fill = defaults.fill;
  options.outer_margin_mm = defaults.outer_margin_mm;
  options.spine_margin_mm = defaults.spine_margin_mm;
  options.creep = defaults.creep;
  options.paper_thickness_mm = defaults.paper_thickness_mm;
  options.marks = defaults.marks;
  options.page_numbers = defaults.page_numbers;
  return options;
}

// Draws the part of `image` that shows, the whole image lying at `target`. Only that part is
// handed to QPainter: at 1600% the whole target is past the raster engine's coordinates.
void draw_visible_part(QPainter& painter, const QImage& image, const QRectF& target, const QRectF& visible) {
  const QRectF shown = target.intersected(visible);
  if (image.isNull() || shown.isEmpty()) {
    return;
  }
  const double sx = image.width() / target.width();
  const double sy = image.height() / target.height();
  const QRect source = QRectF((shown.x() - target.x()) * sx, (shown.y() - target.y()) * sy, shown.width() * sx,
                              shown.height() * sy)
                           .toAlignedRect()
                           .adjusted(-1, -1, 1, 1)
                           .intersected(image.rect());
  if (source.isEmpty()) {
    return;
  }
  painter.drawImage(QRectF(target.x() + source.x() / sx, target.y() + source.y() / sy, source.width() / sx,
                           source.height() / sy),
                    image, source);
}

}  // namespace

BookSheetView::BookSheetView(QWidget* parent) : ZoomableImagePreview(parent) {}

void BookSheetView::set_sheet_points(QSizeF points) {
  const double scale = logicalDpiX() / 72.0;
  const QSize size(std::max(1, static_cast<int>(std::lround(points.width() * scale))),
                   std::max(1, static_cast<int>(std::lround(points.height() * scale))));
  if (size != logical_size()) {
    clear();
    set_logical_size(size);
  }
}

double BookSheetView::whole_factor() const {
  const QSize size = logical_size();
  if (size.isEmpty() || width() <= 0 || height() <= 0) {
    return 0.0;
  }
  const double fit =
      std::min(static_cast<double>(width()) / size.width(), static_cast<double>(height()) / size.height());
  const double factor = std::min(fit, zoom()) * devicePixelRatioF();
  const double pixels = factor * size.width() * factor * size.height();
  return pixels > kMaxRenderPixels ? factor * std::sqrt(kMaxRenderPixels / pixels) : factor;
}

double BookSheetView::current_factor() const { return zoom() * devicePixelRatioF(); }

double BookSheetView::window_pixels() const {
  return width() * devicePixelRatioF() * height() * devicePixelRatioF();
}

void BookSheetView::show_whole(QImage image) {
  whole_ = std::move(image);
  update();
}

void BookSheetView::show_detail(QImage image, QRectF rect) {
  if (image.isNull() && detail_.isNull()) {
    return;
  }
  detail_ = std::move(image);
  detail_rect_ = detail_.isNull() ? QRectF() : rect;
  update();
}

void BookSheetView::clear() {
  whole_ = {};
  detail_ = {};
  detail_rect_ = {};
  update();
}

bool BookSheetView::event(QEvent* event) {
  const bool handled = ZoomableImagePreview::event(event);
  if (event->type() == QEvent::DevicePixelRatioChange) {
    publish_state();  // the renderer asks for the new screen's pixels
  }
  return handled;
}

void BookSheetView::paint_content(QPainter& painter, const QRectF& image_rect) {
  // On whole screen pixels, so a picture rendered at this size is drawn pixel for pixel.
  const double ratio = devicePixelRatioF();
  const QRectF sheet(QPointF(std::round(image_rect.x() * ratio) / ratio, std::round(image_rect.y() * ratio) / ratio),
                     image_rect.size());
  const QRectF visible = sheet.intersected(QRectF(rect()));
  if (visible.isEmpty()) {
    return;
  }
  painter.save();
  painter.setClipRect(visible);
  painter.fillRect(visible, Qt::white);  // color-literal-ok: the paper
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  QRectF whole_target = sheet;
  if (std::abs(whole_.width() / ratio - sheet.width()) < 1.0 &&
      std::abs(whole_.height() / ratio - sheet.height()) < 1.0) {
    whole_target.setSize(QSizeF(whole_.size()) / ratio);
  }
  draw_visible_part(painter, whole_, whole_target, visible);
  if (!detail_.isNull()) {
    const double z = zoom();
    draw_visible_part(painter, detail_, QRectF(sheet.topLeft() + detail_rect_.topLeft() * z, detail_rect_.size() * z),
                      visible);
  }
  painter.restore();
  // The outline, its far edges held just outside the widget when the sheet reaches past it.
  painter.setPen(theme().canvas_document_border);
  painter.drawRect(sheet.adjusted(-1.0, -1.0, 0.0, 0.0).intersected(QRectF(rect()).adjusted(-8.0, -8.0, 8.0, 8.0)));
}

BookSheetPreviews::BookSheetPreviews(QPdfDocument& document, BookSheetView& front, BookSheetView& back)
    : document_(document), front_(front), back_(back) {
  timer_.setSingleShot(true);
  timer_.setInterval(kViewRenderDelayMs);
  QObject::connect(&timer_, &QTimer::timeout, this, [this] { update_wanted(); });
  front_.set_view_changed_callback([this] { schedule(); });
  back_.set_view_changed_callback([this] { schedule(); });
}

BookSheetPreviews::~BookSheetPreviews() {
  front_.set_view_changed_callback({});
  back_.set_view_changed_callback({});
  if (in_flight_.valid()) {
    in_flight_.wait();
  }
}

void BookSheetPreviews::set_book(const PdfBookPrintOptions& options, BookImposition imposition,
                                 std::vector<BookSourcePage> source_pages, int sheet) {
  auto book = std::make_shared<Book>();
  book->options = picture_options(options);
  book->imposition = std::move(imposition);
  book->source_pages = std::move(source_pages);
  if (book_ != nullptr && book->options == book_->options) {
    set_sheet(sheet);
    return;
  }
  const bool rearranged =
      book_ == nullptr || arrangement_options(book->options) != arrangement_options(book_->options);
  const bool same_sheet = !rearranged && sheet == sheet_;
  book_ = std::move(book);
  sheet_ = sheet;
  wholes_.clear();
  const QSizeF points = book_sheet_points(book_->options);
  front_.set_sheet_points(points);
  back_.set_sheet_points(points);
  if (rearranged) {
    ++arrangement_;
  }
  if (!same_sheet) {
    show_sheet();
  }
  // The same sheet with another margin keeps its picture until the new one is ready.
  schedule();
}

void BookSheetPreviews::set_sheet(int sheet) {
  if (sheet == sheet_ || book_ == nullptr) {
    return;
  }
  sheet_ = sheet;
  show_sheet();
  update_wanted();
}

double BookSheetPreviews::dpi_for(const BookSheetView& view, double factor) const {
  // The whole side comes out `factor` times the view's logical width.
  return view.sheet_size().width() * factor * 72.0 / book_sheet_points(book_->options).width();
}

void BookSheetPreviews::schedule() {
  front_.setProperty("bookPreviewReady", false);
  back_.setProperty("bookPreviewReady", false);
  if (!timer_.isActive()) {
    timer_.start();
  }
}

// Puts the wanted sheet's pictures on the views at once: what is rendered already, or blank
// paper. Never the sheet shown before.
void BookSheetPreviews::show_sheet() {
  for (const bool back : {false, true}) {
    BookSheetView& side = view(back);
    side.clear();
    details_[back ? 1 : 0] = {};
    const auto found = wholes_.find({sheet_, back});
    if (found != wholes_.end()) {
      side.show_whole(found->second.image);
    }
    publish(back, false);
  }
}

void BookSheetPreviews::publish(bool back, bool ready) {
  BookSheetView& side = view(back);
  side.setProperty("bookPreviewSheet", side.whole_image().isNull() ? 0 : sheet_ + 1);
  side.setProperty("bookPreviewReady", ready);
}

// Rebuilt from scratch after every change and every render, so requests never pile up.
void BookSheetPreviews::update_wanted() {
  wanted_.clear();
  if (book_ == nullptr || !front_.isVisible()) {
    return;  // the layout gives the views their size with the first show, which asks again
  }
  const int sheets = static_cast<int>(book_->imposition.sheets.size());
  const auto request_for = [this](int sheet, bool back, double factor) {
    Request request;
    request.book = book_;
    request.arrangement = arrangement_;
    request.sheet = sheet;
    request.back = back;
    request.factor = factor;
    request.dpi = dpi_for(view(back), factor);
    return request;
  };
  // Asks for a whole side unless it is there; true when it is.
  const auto want_whole = [&](int sheet, bool back) {
    const double factor = view(back).whole_factor();
    if (factor <= 0.0) {
      return false;
    }
    const auto found = wholes_.find({sheet, back});
    if (found != wholes_.end() && same_factor(found->second.factor, factor)) {
      return true;
    }
    wanted_.push_back(request_for(sheet, back, factor));
    return false;
  };
  std::vector<bool> sides{false};
  if (book_->imposition.two_sided) {
    sides.push_back(true);
  }
  bool ready[2] = {false, false};
  for (const bool back : sides) {
    ready[back ? 1 : 0] = want_whole(sheet_, back);
  }
  for (const bool back : sides) {
    BookSheetView& side = view(back);
    Detail& detail = details_[back ? 1 : 0];
    const double whole_factor = side.whole_factor();
    double factor = side.current_factor();
    const QRectF visible = side.visible_logical_rect();
    if (visible.isEmpty() || factor <= whole_factor * 1.01) {
      side.clear_detail();
      detail = {};
      continue;
    }
    // A quarter of the view more on every side, so a short pan needs no new render, as long
    // as the picture stays within the limit; a window past it gets a coarser one instead.
    const double window = side.window_pixels();
    const double margin = window * 1.5 * 1.5 <= kMaxRenderPixels ? 0.25 : 0.0;
    if (window > kMaxRenderPixels) {
      factor *= std::sqrt(kMaxRenderPixels / window);
    }
    const auto to_pixels = [&factor](const QRectF& rect) {
      return QRectF(rect.topLeft() * factor, rect.size() * factor).toAlignedRect();
    };
    if (detail.book == book_ && detail.sheet == sheet_ && same_factor(detail.factor, factor) &&
        detail.area.contains(to_pixels(visible))) {
      continue;
    }
    const QRectF around =
        visible
            .adjusted(-visible.width() * margin, -visible.height() * margin, visible.width() * margin,
                      visible.height() * margin)
            .intersected(QRectF(QPointF(0.0, 0.0), QSizeF(side.sheet_size())));
    ready[back ? 1 : 0] = false;
    Request request = request_for(sheet_, back, factor);
    request.area = to_pixels(around);
    wanted_.push_back(std::move(request));
  }
  for (const bool back : sides) {
    publish(back, ready[back ? 1 : 0]);
  }
  // The sheets a flip shows next. Everything farther away is let go.
  for (const int sheet : {sheet_ + 1, sheet_ - 1}) {
    if (sheet < 0 || sheet >= sheets) {
      continue;
    }
    for (const bool back : sides) {
      (void)want_whole(sheet, back);
    }
  }
  std::erase_if(wholes_, [this](const auto& entry) { return std::abs(entry.first.first - sheet_) > 1; });
  pump();
}

void BookSheetPreviews::pump() {
  if (busy_ || wanted_.empty()) {
    return;
  }
  const Request request = wanted_.front();
  wanted_.erase(wanted_.begin());
  busy_ = true;
  QPdfDocument* document = &document_;
  // The destructor waits for this, so `this` and the document outlive it.
  in_flight_ = launch_async([this, document, request] {
    QImage image;
    try {
      const Book& book = *request.book;
      image = request.area.isEmpty()
                  ? render_book_sheet_side(*document, book.options, book.imposition, book.source_pages, request.sheet,
                                           request.back, request.dpi)
                  : render_book_sheet_area(*document, book.options, book.imposition, book.source_pages, request.sheet,
                                           request.back, request.dpi, request.area);
    } catch (...) {
      image = {};
    }
    QMetaObject::invokeMethod(
        this,
        [this, request, image = std::move(image)] {
          busy_ = false;
          on_rendered(request, image);
          update_wanted();
        },
        Qt::QueuedConnection);
  });
}

void BookSheetPreviews::on_rendered(const Request& request, const QImage& image) {
  // Another arrangement put other pages on this sheet: nothing of the old one may show.
  if (request.arrangement != arrangement_) {
    return;
  }
  BookSheetView& side = view(request.back);
  const bool current_options = request.book == book_;
  const bool shown = request.sheet == sheet_;
  if (request.area.isEmpty()) {
    if (current_options) {
      wholes_[{request.sheet, request.back}] = Whole{image, request.factor};
    }
    // While a margin is being dragged each render is a step behind: still the right sheet,
    // and better than a picture that stands still until the drag ends.
    if (shown) {
      side.show_whole(image);
      if (!current_options) {
        side.clear_detail();
      }
    }
    return;
  }
  if (shown && current_options) {
    details_[request.back ? 1 : 0] = Detail{request.book, request.sheet, request.factor, request.area};
    side.show_detail(image, QRectF(QPointF(request.area.topLeft()) / request.factor,
                                   QSizeF(request.area.size()) / request.factor));
  }
}

}  // namespace patchy::ui
