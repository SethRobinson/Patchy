#include "ui/pdf_page_view.hpp"

#include "ui/background_workers.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/modifier_names.hpp"
#include "ui/pdf_text_search.hpp"
#include "ui/pdf_text_selection.hpp"
#include "ui/theme_palette.hpp"
#include "ui/ui_profile.hpp"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPen>
#include <QScrollBar>
#include <QTextDocument>
#include <QToolTip>
#include <QTransform>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <string>

namespace patchy::ui {

namespace {

// A whole-page image holds at most this many device pixels; zoomed further, the visible part
// of the page is rendered sharp on its own (a "detail" image) over the whole-page one.
constexpr double kMaxBasePixels = 8.0e6;
constexpr std::size_t kCacheBudgetBytes = std::size_t{512} * 1024U * 1024U;
// After a wheel page turn, wheel input is ignored this long, so the tail of a trackpad
// fling cannot turn several pages.
constexpr qint64 kFlipCooldownMs = 350;
constexpr double kMinZoomFactor = 0.05;
constexpr double kMaxZoomFactor = 16.0;
// Find: how strongly a match tints the page under it, and how near the window's edge the
// current match may sit before the view moves to it.
constexpr double kTextMatchOpacity = 0.42;
constexpr double kCurrentTextMatchOpacity = 0.55;
constexpr double kTextMatchEdge = 12.0;
// Selecting text: how strongly the selection tints the page, how far (in pixels) from a
// line a press still counts as on its text, how far the pointer moves before a press on
// text selects, and how often a drag past the window's edge scrolls.
constexpr double kTextSelectionOpacity = 0.35;
constexpr double kTextHitSlackPixels = 2.0;
constexpr int kSelectDragDistance = 3;
constexpr int kSelectScrollMs = 30;
// Links: the longest address a tooltip shows whole.
constexpr qsizetype kLinkTipAddressLength = 100;

int normalized_turns(int turns) {
  return ((turns % 4) + 4) % 4;
}

QSize unturned_size(QSize turned, int turns) {
  return normalized_turns(turns) % 2 == 1 ? turned.transposed() : turned;
}

// The rectangle of the unturned page that becomes `clip` of the page turned clockwise.
QRect unturned_clip(const QRect& clip, QSize turned_full, int turns) {
  const QSize full = unturned_size(turned_full, turns);
  const int w = full.width();
  const int h = full.height();
  const int x0 = clip.x();
  const int x1 = clip.x() + clip.width();
  const int y0 = clip.y();
  const int y1 = clip.y() + clip.height();
  switch (normalized_turns(turns)) {
    case 1:
      return QRect(QPoint(y0, h - x1), QPoint(y1 - 1, h - x0 - 1));
    case 2:
      return QRect(QPoint(w - x1, h - y1), QPoint(w - x0 - 1, h - y0 - 1));
    case 3:
      return QRect(QPoint(w - y1, x0), QPoint(w - y0 - 1, x1 - 1));
    default:
      return clip;
  }
}

// Renders on a worker. PDFium paints no paper, so the result is composited on white and
// handed back opaque, which also makes it cheap to draw.
QImage render_page(QPdfDocument* document, int page, int turns, QSize turned_full, const QRect& clip) {
  const std::string detail = "page=" + std::to_string(page + 1);
  const UiProfileScope profile_scope("pdf_viewer.render", detail);
  const QSize full = unturned_size(turned_full, turns);
  QPdfDocumentRenderOptions options;
  options.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
  QImage rendered;
  if (clip.isEmpty()) {
    rendered = document->render(page, full, options);
  } else {
    const QRect source = unturned_clip(clip, turned_full, turns);
    options.setScaledSize(full);
    options.setScaledClipRect(source);
    rendered = document->render(page, source.size(), options);
  }
  if (rendered.isNull()) {
    return {};
  }
  if (normalized_turns(turns) != 0) {
    rendered = rendered.transformed(QTransform().rotate(90.0 * normalized_turns(turns)));
  }
  QImage opaque(rendered.size(), QImage::Format_RGB32);
  opaque.fill(Qt::white);  // color-literal-ok: the paper a page is printed on
  QPainter painter(&opaque);
  painter.drawImage(0, 0, rendered);
  painter.end();
  return opaque;
}

bool same_size_within(QSize a, QSize b, double tolerance) {
  if (b.width() <= 0) {
    return false;
  }
  return std::abs(a.width() - b.width()) <= std::max(1.0, tolerance * b.width());
}

QSize device_size(const PageViewRect& rect, double dpr) {
  return {std::max(1, static_cast<int>(std::lround(rect.width * dpr))),
          std::max(1, static_cast<int>(std::lround(rect.height * dpr)))};
}

QSize capped_base_size(QSize full) {
  const double area = static_cast<double>(full.width()) * full.height();
  if (area <= kMaxBasePixels) {
    return full;
  }
  const double scale = std::sqrt(kMaxBasePixels / area);
  return {std::max(1, static_cast<int>(std::lround(full.width() * scale))),
          std::max(1, static_cast<int>(std::lround(full.height() * scale)))};
}

}  // namespace

PdfPageView::PdfPageView(QWidget* parent) : QAbstractScrollArea(parent) {
  setObjectName(QStringLiteral("pdfViewerPageView"));
  setFrameShape(QFrame::NoFrame);
  setFocusPolicy(Qt::StrongFocus);
  viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
  // The pointer over a link shows a hand without a button held.
  viewport()->setMouseTracking(true);
  coalesce_widget_drag_moves(*viewport());
  links_ = new PdfLinkIndex(this);
  connect(links_, &PdfLinkIndex::page_links_ready, this, [this] { update_hover(); });
  selection_ = new PdfTextSelection(this);
  connect(selection_, &PdfTextSelection::page_areas_ready, this, [this] { update_hover(); });
  connect(selection_, &PdfTextSelection::selection_changed, this, [this] {
    viewport()->update();
    emit text_selection_changed();
  });
  select_scroll_timer_.setInterval(kSelectScrollMs);
  connect(&select_scroll_timer_, &QTimer::timeout, this, &PdfPageView::scroll_for_selection_drag);
  horizontalScrollBar()->setSingleStep(48);
  verticalScrollBar()->setSingleStep(48);
  schedule_timer_.setSingleShot(true);
  schedule_timer_.setInterval(0);
  connect(&schedule_timer_, &QTimer::timeout, this, &PdfPageView::update_wanted_renders);
  update_scroll_policies();
}

PdfPageView::~PdfPageView() {
  stop_worker();
}

void PdfPageView::stop_worker() {
  if (in_flight_.valid()) {
    in_flight_.wait();
  }
}

void PdfPageView::set_document(QPdfDocument* document) {
  stop_worker();
  ++document_generation_;
  document_ = document;
  links_->set_document(document);
  selection_->set_document(document);
  press_link_.reset();
  drag_ = MouseDrag::None;
  select_scroll_timer_.stop();
  word_click_timer_.invalidate();
  base_images_.clear();
  detail_images_.clear();
  wanted_.clear();
  thumbnails_.clear();
  page_sizes_.clear();
  if (document_ != nullptr) {
    const int count = document_->pageCount();
    page_sizes_.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int page = 0; page < count; ++page) {
      const QSizeF size = document_->pagePointSize(page);
      page_sizes_.push_back({size.width(), size.height()});
    }
  }
  spreads_ = page_spreads(page_count(), options_.spread, options_.direction);
  paged_row_ = 0;
  last_reported_page_ = -1;
  relayout();
  horizontalScrollBar()->setValue(0);
  verticalScrollBar()->setValue(0);
  notify_current_page();
  schedule_renders();
}

double PdfPageView::base_pixels_per_point() const {
  return std::max(1, logicalDpiX()) / 72.0;
}

double PdfPageView::pixels_per_point() const {
  return base_pixels_per_point() * zoom_factor_;
}

double PdfPageView::zoom_percent() const {
  return zoom_factor_ * 100.0;
}

int PdfPageView::row_at_viewport_middle() const {
  if (layout_.rows.empty()) {
    return 0;
  }
  const double middle = verticalScrollBar()->value() + viewport()->height() / 2.0;
  for (std::size_t index = 0; index < layout_.rows.size(); ++index) {
    if (middle < layout_.rows[index].rect.bottom() + options_.row_gap / 2.0) {
      return layout_.first_row + static_cast<int>(index);
    }
  }
  return layout_.first_row + static_cast<int>(layout_.rows.size()) - 1;
}

int PdfPageView::current_row() const {
  if (spreads_.empty()) {
    return 0;
  }
  return std::clamp(continuous_ ? row_at_viewport_middle() : paged_row_, 0, static_cast<int>(spreads_.size()) - 1);
}

int PdfPageView::current_page() const {
  const auto pages = current_pages();
  return pages.empty() ? 0 : pages.front();
}

std::vector<int> PdfPageView::current_pages() const {
  if (spreads_.empty()) {
    return {};
  }
  auto pages = spreads_[static_cast<std::size_t>(current_row())].pages;
  std::sort(pages.begin(), pages.end());
  return pages;
}

QPointF PdfPageView::content_origin() const {
  return {-static_cast<double>(horizontalScrollBar()->value()), -static_cast<double>(verticalScrollBar()->value())};
}

PdfPageView::Anchor PdfPageView::anchor_at(QPointF viewport_point) const {
  Anchor anchor;
  anchor.viewport = viewport_point;
  if (layout_.pages.empty()) {
    return anchor;
  }
  const QPointF content = viewport_point - content_origin();
  double best = 0.0;
  const PageViewSlot* chosen = nullptr;
  for (const auto& slot : layout_.pages) {
    const double dx = std::max({slot.rect.x - content.x(), 0.0, content.x() - slot.rect.right()});
    const double dy = std::max({slot.rect.y - content.y(), 0.0, content.y() - slot.rect.bottom()});
    const double distance = dx * dx + dy * dy;
    if (chosen == nullptr || distance < best) {
      best = distance;
      chosen = &slot;
    }
  }
  anchor.page = chosen->page;
  anchor.fx = (content.x() - chosen->rect.x) / std::max(1.0, chosen->rect.width);
  anchor.fy = (content.y() - chosen->rect.y) / std::max(1.0, chosen->rect.height);
  return anchor;
}

void PdfPageView::restore_anchor(const Anchor& anchor) {
  for (const auto& slot : layout_.pages) {
    if (slot.page != anchor.page) {
      continue;
    }
    const double x = slot.rect.x + anchor.fx * slot.rect.width - anchor.viewport.x();
    const double y = slot.rect.y + anchor.fy * slot.rect.height - anchor.viewport.y();
    horizontalScrollBar()->setValue(static_cast<int>(std::lround(x)));
    verticalScrollBar()->setValue(static_cast<int>(std::lround(y)));
    return;
  }
}

void PdfPageView::update_scroll_policies() {
  // Fitting never overflows across, and a scroll bar that came and went with the fit would
  // change the width it fits to, so the bars that could flicker are fixed on or off.
  const bool fitted = fit_mode_ != PageFitMode::None;
  setHorizontalScrollBarPolicy(fitted ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
  if (!continuous_ && fit_mode_ == PageFitMode::WholePage) {
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  } else if (continuous_ || fit_mode_ == PageFitMode::Width) {
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  } else {
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  }
}

void PdfPageView::apply_fit(int reference_row) {
  if (fit_mode_ == PageFitMode::None || spreads_.empty()) {
    return;
  }
  const auto& spread = spreads_[static_cast<std::size_t>(std::clamp(reference_row, 0, static_cast<int>(spreads_.size()) - 1))];
  const double fit = fit_pixels_per_point(page_sizes_, spread, options_, fit_mode_, viewport()->width(),
                                          viewport()->height());
  if (fit > 0.0) {
    zoom_factor_ = std::clamp(fit / base_pixels_per_point(), kMinZoomFactor, kMaxZoomFactor);
  }
}

void PdfPageView::update_scroll_ranges() {
  const int width = viewport()->width();
  const int height = viewport()->height();
  auto* horizontal = horizontalScrollBar();
  auto* vertical = verticalScrollBar();
  // A fit lands on the viewport size give or take rounding: that is no overflow, or the
  // arrow keys would scroll one pixel instead of turning the page.
  const auto overflow = [](double content, int viewport) {
    return std::max(0, static_cast<int>(std::ceil(content - 0.5)) - viewport);
  };
  horizontal->setRange(0, overflow(layout_.width, width));
  vertical->setRange(0, overflow(layout_.height, height));
  horizontal->setPageStep(std::max(1, width));
  vertical->setPageStep(std::max(1, height - 48));
}

void PdfPageView::relayout(const std::optional<Anchor>& anchor) {
  const int reference = current_row();
  const double before = zoom_factor_;
  apply_fit(reference);
  std::optional<int> only_row;
  if (!continuous_) {
    only_row = paged_row_;
  }
  layout_ = layout_page_view(page_sizes_, spreads_, options_, pixels_per_point(), viewport()->width(),
                             viewport()->height(), only_row);
  update_scroll_ranges();
  if (anchor.has_value() && anchor->page >= 0) {
    restore_anchor(*anchor);
  }
  // Detail images belong to one zoom; any other zoom drops them.
  detail_images_.clear();
  viewport()->update();
  if (std::abs(before - zoom_factor_) > 1e-9) {
    emit zoom_changed(zoom_percent());
  }
  schedule_renders();
  update_hover();
}

void PdfPageView::scroll_to_row_top(int row) {
  for (std::size_t index = 0; index < layout_.rows.size(); ++index) {
    if (layout_.first_row + static_cast<int>(index) == row) {
      verticalScrollBar()->setValue(static_cast<int>(std::lround(layout_.rows[index].rect.y - options_.margin)));
      return;
    }
  }
}

void PdfPageView::set_current_row(int row, bool at_end) {
  if (spreads_.empty()) {
    return;
  }
  row = std::clamp(row, 0, static_cast<int>(spreads_.size()) - 1);
  if (continuous_) {
    scroll_to_row_top(row);
    notify_current_page();
    return;
  }
  paged_row_ = row;
  relayout();
  verticalScrollBar()->setValue(at_end ? verticalScrollBar()->maximum() : 0);
  auto* horizontal = horizontalScrollBar();
  horizontal->setValue(options_.direction == PageReadingDirection::RightToLeft ? horizontal->maximum() : 0);
  viewport()->update();
  notify_current_page();
}

void PdfPageView::go_to_page(int page) {
  if (spreads_.empty()) {
    return;
  }
  set_current_row(spread_index_for_page(spreads_, std::clamp(page, 0, page_count() - 1)), false);
}

void PdfPageView::go_to_target(const PdfJumpTarget& target) {
  if (spreads_.empty() || !target.valid()) {
    return;
  }
  const int page = std::clamp(target.page, 0, page_count() - 1);
  const int row = spread_index_for_page(spreads_, page);
  if (!continuous_) {
    set_current_row(row, false);
  }
  const PageViewSlot* slot = slot_for_page(page);
  const PageSizePoints size = page_sizes_[static_cast<std::size_t>(page)];
  if (slot == nullptr || !(size.width > 0.0) || !(size.height > 0.0)) {
    if (continuous_) {
      scroll_to_row_top(row);
    }
    notify_current_page();
    return;
  }
  // The point named, kept on its page (Qt PDF measures a link's point on the page the link
  // is on, which can be another size), then turned and scaled like everything on the page.
  const QPointF point(std::clamp(target.location.x(), 0.0, size.width),
                      std::clamp(target.location.y(), 0.0, size.height));
  const QPointF spot = page_area_to_content(*slot, QRectF(point, QSizeF(0.0, 0.0))).topLeft();
  auto* horizontal = horizontalScrollBar();
  auto* vertical = verticalScrollBar();
  vertical->setValue(static_cast<int>(std::lround(spot.y() - options_.margin)));
  if (horizontal->maximum() > 0) {
    const double left = horizontal->value();
    if (spot.x() < left || spot.x() > left + viewport()->width() - options_.margin) {
      horizontal->setValue(static_cast<int>(std::lround(spot.x() - options_.margin)));
    }
  }
  viewport()->update();
  notify_current_page();
}

PdfViewPosition PdfPageView::view_position() const {
  PdfViewPosition position;
  position.page = current_page();
  const Anchor anchor = anchor_at(QPointF(0.0, 0.0));
  position.anchor_page = anchor.page;
  position.fx = anchor.fx;
  position.fy = anchor.fy;
  return position;
}

void PdfPageView::restore_view_position(const PdfViewPosition& position) {
  if (spreads_.empty()) {
    return;
  }
  const int page = std::clamp(position.page, 0, page_count() - 1);
  if (!continuous_) {
    const int row = spread_index_for_page(spreads_, page);
    if (row != paged_row_) {
      set_current_row(row, false);
    }
  }
  if (position.anchor_page >= 0 && slot_for_page(position.anchor_page) != nullptr) {
    Anchor anchor;
    anchor.page = position.anchor_page;
    anchor.fx = position.fx;
    anchor.fy = position.fy;
    restore_anchor(anchor);
  } else if (continuous_) {
    scroll_to_row_top(spread_index_for_page(spreads_, page));
  }
  viewport()->update();
  notify_current_page();
}

void PdfPageView::next_row() {
  set_current_row(current_row() + 1, false);
}

void PdfPageView::previous_row() {
  set_current_row(current_row() - 1, false);
}

void PdfPageView::first_page() {
  set_current_row(0, false);
}

void PdfPageView::last_page() {
  set_current_row(static_cast<int>(spreads_.size()) - 1, false);
}

void PdfPageView::set_spread_mode(PageSpreadMode mode) {
  if (mode == options_.spread) {
    return;
  }
  const int page = current_page();
  options_.spread = mode;
  spreads_ = page_spreads(page_count(), options_.spread, options_.direction);
  paged_row_ = spread_index_for_page(spreads_, page);
  relayout();
  go_to_page(page);
  emit view_options_changed();
}

void PdfPageView::set_reading_direction(PageReadingDirection direction) {
  if (direction == options_.direction) {
    return;
  }
  const int page = current_page();
  options_.direction = direction;
  spreads_ = page_spreads(page_count(), options_.spread, options_.direction);
  paged_row_ = spread_index_for_page(spreads_, page);
  relayout();
  go_to_page(page);
  emit view_options_changed();
}

void PdfPageView::set_continuous(bool continuous) {
  if (continuous == continuous_) {
    return;
  }
  const int page = current_page();
  continuous_ = continuous;
  paged_row_ = spread_index_for_page(spreads_, page);
  update_scroll_policies();
  relayout();
  go_to_page(page);
  emit view_options_changed();
}

void PdfPageView::rotate_clockwise() {
  const int page = current_page();
  options_.quarter_turns = normalized_turns(options_.quarter_turns + 1);
  relayout();
  go_to_page(page);
  emit view_options_changed();
}

void PdfPageView::set_fit_mode(PageFitMode mode) {
  const int page = current_page();
  fit_mode_ = mode;
  update_scroll_policies();
  relayout();
  go_to_page(page);
  emit zoom_changed(zoom_percent());
}

void PdfPageView::zoom_about(double new_pixels_per_point, QPointF viewport_anchor) {
  const Anchor anchor = anchor_at(viewport_anchor);
  fit_mode_ = PageFitMode::None;
  zoom_factor_ = std::clamp(new_pixels_per_point / base_pixels_per_point(), kMinZoomFactor, kMaxZoomFactor);
  update_scroll_policies();
  relayout(anchor);
  emit zoom_changed(zoom_percent());
  notify_current_page();
}

void PdfPageView::set_zoom_percent(double percent) {
  const QPointF centre(viewport()->width() / 2.0, viewport()->height() / 2.0);
  zoom_about(base_pixels_per_point() * percent / 100.0, centre);
}

void PdfPageView::zoom_in() {
  set_zoom_percent(next_page_view_zoom(zoom_percent(), 1));
}

void PdfPageView::zoom_out() {
  set_zoom_percent(next_page_view_zoom(zoom_percent(), -1));
}

void PdfPageView::notify_current_page() {
  const int page = current_page();
  if (page != last_reported_page_) {
    last_reported_page_ = page;
    emit current_page_changed(page);
  }
}

void PdfPageView::request_thumbnail(int page, QSize size) {
  if (document_ == nullptr || page < 0 || page >= page_count() || size.isEmpty()) {
    return;
  }
  const PageSizePoints turned =
      turned_page_size(page_sizes_[static_cast<std::size_t>(page)], options_.quarter_turns);
  if (!(turned.width > 0.0) || !(turned.height > 0.0)) {
    return;
  }
  const double scale = std::min(size.width() / turned.width, size.height() / turned.height);
  RenderRequest request;
  request.page = page;
  request.turns = options_.quarter_turns;
  request.full_size = QSize(std::max(1, static_cast<int>(std::lround(turned.width * scale))),
                            std::max(1, static_cast<int>(std::lround(turned.height * scale))));
  request.thumbnail = true;
  std::erase_if(thumbnails_, [page](const RenderRequest& queued) { return queued.page == page; });
  // The newest request is the row the sidebar just scrolled to: it goes first.
  thumbnails_.insert(thumbnails_.begin(), request);
  schedule_renders();
}

bool PdfPageView::render_pending() const {
  return busy_ || !wanted_.empty() || !thumbnails_.empty() || schedule_timer_.isActive();
}

int PdfPageView::cached_width_for_testing(int page) const {
  int width = 0;
  if (const auto it = base_images_.find(page); it != base_images_.end()) {
    width = it->second.full_size.width();
  }
  if (const auto it = detail_images_.find(page); it != detail_images_.end()) {
    width = std::max(width, it->second.full_size.width());
  }
  return width;
}

void PdfPageView::schedule_renders() {
  if (!schedule_timer_.isActive()) {
    schedule_timer_.start();
  }
}

bool PdfPageView::covers(const RenderRequest& request) const {
  if (request.clip.isEmpty()) {
    const auto it = base_images_.find(request.page);
    return it != base_images_.end() && it->second.turns == request.turns &&
           same_size_within(it->second.full_size, request.full_size, 0.02);
  }
  const auto it = detail_images_.find(request.page);
  return it != detail_images_.end() && it->second.turns == request.turns &&
         it->second.full_size == request.full_size && it->second.clip.contains(request.clip);
}

void PdfPageView::update_wanted_renders() {
  wanted_.clear();
  protected_pages_.clear();
  if (document_ == nullptr || layout_.pages.empty()) {
    pump_renders();
    return;
  }
  const double dpr = viewport()->devicePixelRatioF();
  const QRectF visible(horizontalScrollBar()->value(), verticalScrollBar()->value(), viewport()->width(),
                       viewport()->height());
  const QPointF centre = visible.center();
  std::vector<const PageViewSlot*> on_screen;
  for (const auto& slot : layout_.pages) {
    const QRectF rect(slot.rect.x, slot.rect.y, slot.rect.width, slot.rect.height);
    if (rect.intersects(visible)) {
      on_screen.push_back(&slot);
    }
  }
  std::sort(on_screen.begin(), on_screen.end(), [&centre](const PageViewSlot* a, const PageViewSlot* b) {
    const auto distance = [&centre](const PageViewSlot* slot) {
      const double dx = slot->rect.x + slot->rect.width / 2.0 - centre.x();
      const double dy = slot->rect.y + slot->rect.height / 2.0 - centre.y();
      return dx * dx + dy * dy;
    };
    return distance(a) < distance(b);
  });
  const auto want = [this](const RenderRequest& request) {
    protected_pages_.push_back(request.page);
    if (!covers(request)) {
      wanted_.push_back(request);
    }
  };
  {
    std::vector<int> pages;
    pages.reserve(on_screen.size());
    for (const auto* slot : on_screen) {
      pages.push_back(slot->page);
    }
    if (search_ != nullptr) {
      search_->set_visible_pages(pages);
    }
    // The links and the text areas of the pages on screen, so the pointer finds them.
    links_->request_pages(pages);
    selection_->request_pages(pages);
  }
  // 1. Every page on screen, whole, nearest the middle first.
  for (const auto* slot : on_screen) {
    RenderRequest request;
    request.page = slot->page;
    request.turns = options_.quarter_turns;
    request.full_size = capped_base_size(device_size(slot->rect, dpr));
    want(request);
  }
  // 2. The visible part of pages zoomed past a whole-page image, a quarter window around it.
  std::vector<int> detailed;
  for (const auto* slot : on_screen) {
    const QSize full = device_size(slot->rect, dpr);
    if (capped_base_size(full) == full) {
      continue;
    }
    const QRectF page_rect(slot->rect.x, slot->rect.y, slot->rect.width, slot->rect.height);
    const QRectF around = visible.adjusted(-visible.width() / 4.0, -visible.height() / 4.0, visible.width() / 4.0,
                                           visible.height() / 4.0)
                              .intersected(page_rect);
    const QRectF needed = visible.intersected(page_rect);
    const auto to_device = [&](const QRectF& rect) {
      return QRect(QPoint(static_cast<int>(std::floor((rect.left() - page_rect.left()) * dpr)),
                          static_cast<int>(std::floor((rect.top() - page_rect.top()) * dpr))),
                   QPoint(static_cast<int>(std::ceil((rect.right() - page_rect.left()) * dpr)) - 1,
                          static_cast<int>(std::ceil((rect.bottom() - page_rect.top()) * dpr)) - 1))
          .intersected(QRect(QPoint(0, 0), full));
    };
    RenderRequest request;
    request.page = slot->page;
    request.turns = options_.quarter_turns;
    request.full_size = full;
    request.clip = to_device(needed);
    detailed.push_back(slot->page);
    if (request.clip.isEmpty() || covers(request)) {
      continue;
    }
    request.clip = to_device(around);
    wanted_.push_back(request);
  }
  std::erase_if(detail_images_, [&detailed](const auto& entry) {
    return std::find(detailed.begin(), detailed.end(), entry.first) == detailed.end();
  });
  // 3. Prefetch: the rows either side, so a page turn shows a sharp page at once.
  if (continuous_) {
    const QRectF nearby = visible.adjusted(0.0, -visible.height(), 0.0, visible.height());
    for (const auto& slot : layout_.pages) {
      const QRectF rect(slot.rect.x, slot.rect.y, slot.rect.width, slot.rect.height);
      if (!rect.intersects(visible) && rect.intersects(nearby)) {
        RenderRequest request;
        request.page = slot.page;
        request.turns = options_.quarter_turns;
        request.full_size = capped_base_size(device_size(slot.rect, dpr));
        want(request);
      }
    }
  } else {
    for (const int row : {paged_row_ + 1, paged_row_ - 1, paged_row_ + 2}) {
      if (row < 0 || row >= static_cast<int>(spreads_.size())) {
        continue;
      }
      double scale = pixels_per_point();
      if (fit_mode_ != PageFitMode::None) {
        const double fit = fit_pixels_per_point(page_sizes_, spreads_[static_cast<std::size_t>(row)], options_,
                                                fit_mode_, viewport()->width(), viewport()->height());
        if (fit > 0.0) {
          scale = fit;
        }
      }
      for (const int page : spreads_[static_cast<std::size_t>(row)].pages) {
        const PageSizePoints size = turned_page_size(page_sizes_[static_cast<std::size_t>(page)], options_.quarter_turns);
        RenderRequest request;
        request.page = page;
        request.turns = options_.quarter_turns;
        request.full_size = capped_base_size(device_size({0.0, 0.0, size.width * scale, size.height * scale}, dpr));
        want(request);
      }
    }
  }
  pump_renders();
}

void PdfPageView::pump_renders() {
  if (busy_ || document_ == nullptr) {
    return;
  }
  RenderRequest request;
  if (!wanted_.empty()) {
    request = wanted_.front();
    wanted_.erase(wanted_.begin());
  } else if (!thumbnails_.empty()) {
    request = thumbnails_.front();
    thumbnails_.erase(thumbnails_.begin());
  } else {
    return;
  }
  busy_ = true;
  QPdfDocument* document = document_;
  const std::uint64_t generation = document_generation_;
  // PDFium serializes every call behind Qt PDF's lock, so one worker is all a document can
  // use. The destructor and set_document wait for it before the document can go away.
  in_flight_ = launch_async([this, document, request, generation] {
    QImage image;
    try {
      image = render_page(document, request.page, request.turns, request.full_size, request.clip);
    } catch (...) {
      image = QImage();
    }
    QMetaObject::invokeMethod(
        this,
        [this, request, image = std::move(image), generation] {
          busy_ = false;
          if (generation == document_generation_) {
            on_rendered(request, image);
          }
          update_wanted_renders();
        },
        Qt::QueuedConnection);
  });
}

void PdfPageView::on_rendered(const RenderRequest& request, const QImage& image) {
  if (request.thumbnail) {
    if (!image.isNull()) {
      emit thumbnail_ready(request.page, image);
    }
    return;
  }
  CachedImage cached;
  cached.image = image;  // a failed render stays null: drawn as a blank page, never retried
  cached.turns = request.turns;
  cached.full_size = request.full_size;
  cached.clip = request.clip;
  cached.last_used = ++use_clock_;
  if (request.clip.isEmpty()) {
    base_images_[request.page] = std::move(cached);
  } else {
    detail_images_[request.page] = std::move(cached);
  }
  evict_cache();
  viewport()->update();
}

void PdfPageView::evict_cache() {
  std::size_t total = 0;
  for (const auto& [page, cached] : base_images_) {
    total += static_cast<std::size_t>(cached.image.sizeInBytes());
  }
  for (const auto& [page, cached] : detail_images_) {
    total += static_cast<std::size_t>(cached.image.sizeInBytes());
  }
  while (total > kCacheBudgetBytes) {
    auto oldest = base_images_.end();
    for (auto it = base_images_.begin(); it != base_images_.end(); ++it) {
      if (std::find(protected_pages_.begin(), protected_pages_.end(), it->first) != protected_pages_.end()) {
        continue;
      }
      if (oldest == base_images_.end() || it->second.last_used < oldest->second.last_used) {
        oldest = it;
      }
    }
    if (oldest == base_images_.end()) {
      return;
    }
    total -= static_cast<std::size_t>(oldest->second.image.sizeInBytes());
    base_images_.erase(oldest);
  }
}

void PdfPageView::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(viewport());
  const auto& palette = theme();
  painter.fillRect(viewport()->rect(), palette.canvas_backdrop);
  if (layout_.pages.empty()) {
    return;
  }
  const QPointF origin = content_origin();
  const QRectF visible(QPointF(0.0, 0.0), QSizeF(viewport()->size()));
  std::vector<std::pair<const PageViewSlot*, QRectF>> drawn;
  for (const auto& slot : layout_.pages) {
    const QRectF target = QRectF(slot.rect.x, slot.rect.y, slot.rect.width, slot.rect.height).translated(origin);
    if (target.intersects(visible)) {
      drawn.emplace_back(&slot, target);
    }
  }
  // Outlines first and pages over them, so the two pages of a spread meet without a line.
  painter.setPen(Qt::NoPen);
  painter.setBrush(palette.canvas_document_border);
  for (const auto& [slot, target] : drawn) {
    painter.drawRect(target.adjusted(-1.0, -1.0, 1.0, 1.0));
  }
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  for (const auto& [slot, target] : drawn) {
    painter.fillRect(target, Qt::white);  // color-literal-ok: the paper a page is printed on
    if (auto it = base_images_.find(slot->page); it != base_images_.end() && !it->second.image.isNull()) {
      it->second.last_used = ++use_clock_;
      const QImage& image = it->second.image;
      const int delta = normalized_turns(options_.quarter_turns - it->second.turns);
      if (delta == 0) {
        painter.drawImage(target, image);
      } else {
        // Rotated a moment ago: show the old render turned until the new one arrives.
        painter.save();
        painter.translate(target.center());
        painter.rotate(90.0 * delta);
        const QSizeF size = delta % 2 == 1 ? target.size().transposed() : target.size();
        painter.drawImage(QRectF(QPointF(-size.width() / 2.0, -size.height() / 2.0), size), image);
        painter.restore();
      }
    }
    if (auto it = detail_images_.find(slot->page); it != detail_images_.end() && !it->second.image.isNull() &&
                                                   it->second.turns == options_.quarter_turns) {
      const CachedImage& detail = it->second;
      const double scale = target.width() / std::max(1, detail.full_size.width());
      const QRectF dest(target.x() + detail.clip.x() * scale, target.y() + detail.clip.y() * scale,
                        detail.clip.width() * scale, detail.clip.height() * scale);
      painter.drawImage(dest, detail.image);
    }
  }
  if (!selection_->empty()) {
    for (const auto& [slot, target] : drawn) {
      paint_text_selection(painter, *slot, origin, target);
    }
  }
  if (search_ != nullptr && search_->active()) {
    for (const auto& [slot, target] : drawn) {
      paint_text_matches(painter, *slot, origin, target);
    }
  }
}

void PdfPageView::set_text_search(PdfTextSearch* search) {
  if (search_ == search) {
    return;
  }
  if (search_ != nullptr) {
    disconnect(search_, nullptr, this, nullptr);
  }
  search_ = search;
  if (search_ != nullptr) {
    connect(search_, &PdfTextSearch::highlights_changed, this, [this] { viewport()->update(); });
    connect(search_, &PdfTextSearch::current_match_changed, this, &PdfPageView::show_current_text_match);
    connect(search_, &PdfTextSearch::current_match_located, this, &PdfPageView::show_current_text_match);
  }
  viewport()->update();
}

const PageViewSlot* PdfPageView::slot_for_page(int page) const {
  for (const auto& slot : layout_.pages) {
    if (slot.page == page) {
      return &slot;
    }
  }
  return nullptr;
}

QRectF PdfPageView::page_area_to_content(const PageViewSlot& slot, const QRectF& area) const {
  const PageSizePoints size = page_sizes_[static_cast<std::size_t>(slot.page)];
  if (!(size.width > 0.0) || !(size.height > 0.0)) {
    return {};
  }
  // The view's quarter turns, clockwise, then the page's place and scale on the content.
  QRectF turned = area;
  switch (normalized_turns(options_.quarter_turns)) {
    case 1:
      turned = QRectF(size.height - area.bottom(), area.left(), area.height(), area.width());
      break;
    case 2:
      turned = QRectF(size.width - area.right(), size.height - area.bottom(), area.width(), area.height());
      break;
    case 3:
      turned = QRectF(area.top(), size.width - area.right(), area.height(), area.width());
      break;
    default:
      break;
  }
  const PageSizePoints page = turned_page_size(size, options_.quarter_turns);
  const double scale_x = slot.rect.width / page.width;
  const double scale_y = slot.rect.height / page.height;
  return {slot.rect.x + turned.x() * scale_x, slot.rect.y + turned.y() * scale_y, turned.width() * scale_x,
          turned.height() * scale_y};
}

QRectF PdfPageView::current_text_match_area() const {
  if (search_ == nullptr) {
    return {};
  }
  const auto current = search_->current_match();
  if (!current.valid()) {
    return {};
  }
  const PageViewSlot* slot = slot_for_page(current.page);
  const auto* found = search_->page_matches(current.page);
  if (slot == nullptr || found == nullptr || static_cast<std::size_t>(current.index) >= found->rects.size()) {
    return {};
  }
  QRectF area;
  for (const QRectF& rect : found->rects[static_cast<std::size_t>(current.index)]) {
    area = area.united(page_area_to_content(*slot, rect));
  }
  return area;
}

QRectF PdfPageView::current_text_match_rect_for_testing() const {
  const QRectF area = current_text_match_area();
  return area.isEmpty() ? QRectF() : area.translated(content_origin());
}

void PdfPageView::show_current_text_match() {
  if (search_ == nullptr || spreads_.empty()) {
    return;
  }
  const auto current = search_->current_match();
  if (!current.valid() || current.page >= page_count()) {
    return;
  }
  const int row = spread_index_for_page(spreads_, current.page);
  if (!continuous_ && row != paged_row_) {
    set_current_row(row, false);
  }
  auto* horizontal = horizontalScrollBar();
  auto* vertical = verticalScrollBar();
  const QRectF visible(horizontal->value(), vertical->value(), viewport()->width(), viewport()->height());
  const QRectF area = current_text_match_area();
  if (area.isEmpty()) {
    // Not placed on its page yet: show the page when none of it is on screen.
    const PageViewSlot* slot = slot_for_page(current.page);
    if (continuous_ && slot != nullptr &&
        !QRectF(slot->rect.x, slot->rect.y, slot->rect.width, slot->rect.height).intersects(visible)) {
      scroll_to_row_top(row);
    }
    notify_current_page();
    return;
  }
  if (area.left() < visible.left() + kTextMatchEdge || area.right() > visible.right() - kTextMatchEdge) {
    horizontal->setValue(static_cast<int>(std::lround(area.center().x() - visible.width() / 2.0)));
  }
  if (area.top() < visible.top() + kTextMatchEdge || area.bottom() > visible.bottom() - kTextMatchEdge) {
    vertical->setValue(static_cast<int>(std::lround(area.center().y() - visible.height() / 2.0)));
  }
  notify_current_page();
}

void PdfPageView::paint_text_matches(QPainter& painter, const PageViewSlot& slot, QPointF origin,
                                     const QRectF& target) {
  const auto* found = search_->page_matches(slot.page);
  if (found == nullptr) {
    return;
  }
  const auto current = search_->current_match();
  const QRectF window(QPointF(0.0, 0.0), QSizeF(viewport()->size()));
  // One path per color, filled by winding: line pieces that overlap are tinted once.
  QPainterPath others;
  others.setFillRule(Qt::WindingFill);
  QPainterPath chosen;
  chosen.setFillRule(Qt::WindingFill);
  for (std::size_t index = 0; index < found->rects.size(); ++index) {
    const bool is_current = current.page == slot.page && current.index == static_cast<int>(index);
    for (const QRectF& rect : found->rects[index]) {
      const QRectF mark = page_area_to_content(slot, rect).translated(origin).adjusted(-1.0, -1.0, 1.0, 1.0);
      if (mark.intersects(window)) {
        (is_current ? chosen : others).addRect(mark);
      }
    }
  }
  if (others.isEmpty() && chosen.isEmpty()) {
    return;
  }
  const auto& palette = theme();
  painter.save();
  painter.setClipRect(target);
  QColor tint = palette.pdf_find_match;
  tint.setAlphaF(static_cast<float>(kTextMatchOpacity));
  painter.fillPath(others, tint);
  if (!chosen.isEmpty()) {
    QColor strong = palette.pdf_find_current_match;
    strong.setAlphaF(static_cast<float>(kCurrentTextMatchOpacity));
    painter.fillPath(chosen, strong);
    painter.setPen(QPen(palette.pdf_find_current_match, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(chosen.simplified());
  }
  painter.restore();
}

void PdfPageView::resizeEvent(QResizeEvent* event) {
  QAbstractScrollArea::resizeEvent(event);
  // The point of the page at the top left stays there, whatever the new zoom.
  const Anchor anchor = anchor_at(QPointF(0.0, 0.0));
  relayout(continuous_ ? std::optional<Anchor>(anchor) : std::nullopt);
  notify_current_page();
}

void PdfPageView::wheelEvent(QWheelEvent* event) {
  if (event->modifiers().testFlag(Qt::ControlModifier)) {
    const double steps = event->angleDelta().y() / 120.0;
    if (steps != 0.0) {
      zoom_about(pixels_per_point() * std::pow(1.2, steps), event->position());
    }
    event->accept();
    return;
  }
  const int dy = event->angleDelta().y();
  if (continuous_ || dy == 0 || event->modifiers().testFlag(Qt::ShiftModifier)) {
    QAbstractScrollArea::wheelEvent(event);
    return;
  }
  // One row at a time: scroll inside a zoomed page first, then turn the page at its edge.
  auto* vertical = verticalScrollBar();
  const bool at_edge = dy < 0 ? vertical->value() >= vertical->maximum() : vertical->value() <= vertical->minimum();
  if (!at_edge) {
    wheel_flip_accumulator_ = 0.0;
    QAbstractScrollArea::wheelEvent(event);
    return;
  }
  event->accept();
  if (last_flip_.isValid() && last_flip_.elapsed() < kFlipCooldownMs) {
    last_flip_.restart();
    return;
  }
  wheel_flip_accumulator_ += dy;
  if (std::abs(wheel_flip_accumulator_) < 120.0) {
    return;
  }
  const bool forward = wheel_flip_accumulator_ < 0.0;
  wheel_flip_accumulator_ = 0.0;
  const int row = current_row() + (forward ? 1 : -1);
  if (row < 0 || row >= static_cast<int>(spreads_.size())) {
    return;
  }
  set_current_row(row, !forward);
  last_flip_.restart();
}

void PdfPageView::keyPressEvent(QKeyEvent* event) {
  auto* vertical = verticalScrollBar();
  auto* horizontal = horizontalScrollBar();
  const bool rtl = options_.direction == PageReadingDirection::RightToLeft;
  const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
  const auto page_forward = [&] {
    if (!continuous_ && vertical->value() < vertical->maximum()) {
      vertical->setValue(vertical->value() + vertical->pageStep());
    } else if (continuous_) {
      vertical->setValue(vertical->value() + vertical->pageStep());
    } else {
      next_row();
    }
  };
  const auto page_back = [&] {
    if (!continuous_ && vertical->value() > vertical->minimum()) {
      vertical->setValue(vertical->value() - vertical->pageStep());
    } else if (continuous_) {
      vertical->setValue(vertical->value() - vertical->pageStep());
    } else if (current_row() > 0) {
      set_current_row(current_row() - 1, true);
    }
  };
  switch (event->key()) {
    case Qt::Key_PageDown:
      page_forward();
      break;
    case Qt::Key_PageUp:
      page_back();
      break;
    case Qt::Key_Space:
      shift ? page_back() : page_forward();
      break;
    case Qt::Key_Home:
      first_page();
      break;
    case Qt::Key_End:
      last_page();
      break;
    case Qt::Key_Right:
    case Qt::Key_Left: {
      if (horizontal->maximum() > 0) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
      }
      const bool towards_right = event->key() == Qt::Key_Right;
      (towards_right != rtl) ? next_row() : previous_row();
      break;
    }
    case Qt::Key_Down:
    case Qt::Key_Up:
      if (!continuous_ && vertical->maximum() == 0) {
        event->key() == Qt::Key_Down ? next_row() : previous_row();
        break;
      }
      QAbstractScrollArea::keyPressEvent(event);
      return;
    case Qt::Key_Escape:
      emit escape_pressed();
      break;
    default:
      QAbstractScrollArea::keyPressEvent(event);
      return;
  }
  event->accept();
}

void PdfPageView::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
    const QPoint position = event->position().toPoint();
    press_position_ = position;
    pan_last_ = position;
    press_moved_ = false;
    press_link_.reset();
    press_on_text_ = false;
    select_started_ = false;
    select_scroll_timer_.stop();
    event->accept();
    if (event->button() == Qt::LeftButton) {
      press_page_point_ = page_point_at(event->position(), false);
      press_on_text_ = text_under(event->position());
      // A third click right behind the double-click that selected a word selects its line.
      const bool third_click =
          word_click_timer_.isValid() && word_click_timer_.elapsed() < QApplication::doubleClickInterval() &&
          (position - word_click_position_).manhattanLength() < QApplication::startDragDistance();
      word_click_timer_.invalidate();
      if (third_click && press_on_text_) {
        selection_->select_line(press_page_point_.page, press_page_point_.point);
        drag_ = MouseDrag::None;
        return;
      }
      if (event->modifiers().testFlag(Qt::ShiftModifier) && selection_->has_anchor()) {
        // Shift+click reaches from where the selection started to here, and a drag goes on
        // from there.
        drag_ = MouseDrag::Select;
        select_started_ = true;
        viewport()->setCursor(Qt::IBeamCursor);
        drag_text_selection_to(position);
        return;
      }
      if (const PdfPageLink* link = link_at(event->position()); link != nullptr) {
        press_link_ = *link;
      }
      if (press_on_text_ && !press_link_.has_value()) {
        drag_ = MouseDrag::Select;
        viewport()->setCursor(Qt::IBeamCursor);
        return;
      }
    }
    drag_ = MouseDrag::Pan;
    // A press on a link keeps the hand that points until it turns into a drag.
    if (!press_link_.has_value()) {
      viewport()->setCursor(Qt::ClosedHandCursor);
    }
    return;
  }
  QAbstractScrollArea::mousePressEvent(event);
}

void PdfPageView::mouseMoveEvent(QMouseEvent* event) {
  const QPoint position = event->position().toPoint();
  hover_position_ = position;
  if (drag_ == MouseDrag::Select) {
    if (!select_started_) {
      if ((position - press_position_).manhattanLength() < kSelectDragDistance) {
        event->accept();
        return;
      }
      begin_text_selection_drag();
    }
    drag_text_selection_to(position);
    event->accept();
    return;
  }
  if (drag_ == MouseDrag::Pan) {
    if (!press_moved_ && (position - press_position_).manhattanLength() >= QApplication::startDragDistance()) {
      press_moved_ = true;
      if (press_link_.has_value() && press_on_text_) {
        // The press on a link has become a drag over its text: select from where it began.
        drag_ = MouseDrag::Select;
        viewport()->setCursor(Qt::IBeamCursor);
        begin_text_selection_drag();
        drag_text_selection_to(position);
        event->accept();
        return;
      }
      if (press_link_.has_value()) {
        // The press on a link that is not text has become a drag: pan from here, no jump.
        pan_last_ = position;
        viewport()->setCursor(Qt::ClosedHandCursor);
      }
    }
    if (press_link_.has_value() && !press_moved_) {
      event->accept();
      return;
    }
    const QPoint delta = position - pan_last_;
    pan_last_ = position;
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
    event->accept();
    return;
  }
  update_hover();
  QAbstractScrollArea::mouseMoveEvent(event);
}

void PdfPageView::mouseReleaseEvent(QMouseEvent* event) {
  if (drag_ == MouseDrag::Select || drag_ == MouseDrag::Pan) {
    const bool selecting = drag_ == MouseDrag::Select;
    drag_ = MouseDrag::None;
    select_scroll_timer_.stop();
    const std::optional<PdfPageLink> link = std::move(press_link_);
    press_link_.reset();
    const bool left = event->button() == Qt::LeftButton;
    const bool clicked_link = left && !selecting && link.has_value() && !press_moved_;
    if (left && selecting && !select_started_) {
      // A click on text: nothing is selected any more, and Shift+click reaches from here.
      selection_->set_anchor(press_page_point_.page, press_page_point_.point);
    } else if (left && !selecting && !link.has_value() && !press_moved_) {
      // A click beside the text.
      selection_->clear();
    }
    hover_position_ = event->position().toPoint();
    hover_ = Hover::None;
    viewport()->unsetCursor();
    update_hover();
    event->accept();
    if (clicked_link) {
      activate_link(*link, event->modifiers(), event->globalPosition().toPoint());
    }
    return;
  }
  QAbstractScrollArea::mouseReleaseEvent(event);
}

void PdfPageView::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    // The second click on a link, or right behind a click that followed one (the page under
    // the pointer has changed), is another click, never full screen.
    const bool behind_link_click =
        link_click_timer_.isValid() && link_click_timer_.elapsed() < QApplication::doubleClickInterval();
    if (behind_link_click || link_at(event->position()) != nullptr) {
      mousePressEvent(event);
      return;
    }
    drag_ = MouseDrag::None;
    press_link_.reset();
    select_scroll_timer_.stop();
    if (text_under(event->position())) {
      // On text a double-click selects the word; full screen is a double-click beside it.
      const PagePoint spot = page_point_at(event->position(), false);
      selection_->select_word(spot.page, spot.point);
      word_click_timer_.restart();
      word_click_position_ = event->position().toPoint();
      event->accept();
      return;
    }
    viewport()->unsetCursor();
    hover_ = Hover::None;
    emit full_screen_toggle_requested();
    event->accept();
    return;
  }
  QAbstractScrollArea::mouseDoubleClickEvent(event);
}

void PdfPageView::scrollContentsBy(int dx, int dy) {
  Q_UNUSED(dx);
  Q_UNUSED(dy);
  viewport()->update();
  notify_current_page();
  schedule_renders();
  update_hover();
  if (drag_ == MouseDrag::Select && select_started_) {
    // The page moved under a pointer that is selecting: the selection reaches to what is
    // under it now.
    if (const PagePoint spot = page_point_at(QPointF(select_position_), true); spot.page >= 0) {
      selection_->select_to(spot.page, spot.point);
    }
  }
}

// --- Selecting text (docs/pdf-viewer-selection.md) ---

QPointF PdfPageView::content_to_page_point(const PageViewSlot& slot, QPointF content) const {
  const PageSizePoints size = page_sizes_[static_cast<std::size_t>(slot.page)];
  if (!(size.width > 0.0) || !(size.height > 0.0) || !(slot.rect.width > 0.0) || !(slot.rect.height > 0.0)) {
    return {};
  }
  // The way back from page_area_to_content: off the page's place and scale, then out of
  // the view's quarter turns.
  const PageSizePoints turned = turned_page_size(size, options_.quarter_turns);
  const double x = (content.x() - slot.rect.x) * turned.width / slot.rect.width;
  const double y = (content.y() - slot.rect.y) * turned.height / slot.rect.height;
  switch (normalized_turns(options_.quarter_turns)) {
    case 1:
      return {y, size.height - x};
    case 2:
      return {size.width - x, size.height - y};
    case 3:
      return {size.width - y, x};
    default:
      return {x, y};
  }
}

PdfPageView::PagePoint PdfPageView::page_point_at(QPointF viewport_point, bool nearest) const {
  const QPointF content = viewport_point - content_origin();
  const PageViewSlot* chosen = nullptr;
  double best = 0.0;
  for (const auto& slot : layout_.pages) {
    const double dx = std::max({slot.rect.x - content.x(), 0.0, content.x() - slot.rect.right()});
    const double dy = std::max({slot.rect.y - content.y(), 0.0, content.y() - slot.rect.bottom()});
    const double distance = dx * dx + dy * dy;
    if (distance <= 0.0) {
      chosen = &slot;
      break;
    }
    if (nearest && (chosen == nullptr || distance < best)) {
      best = distance;
      chosen = &slot;
    }
  }
  if (chosen == nullptr) {
    return {};
  }
  return {chosen->page, content_to_page_point(*chosen, content)};
}

bool PdfPageView::text_under(QPointF viewport_point) const {
  const PagePoint spot = page_point_at(viewport_point, false);
  return spot.page >= 0 &&
         selection_->text_at(spot.page, spot.point, kTextHitSlackPixels / std::max(0.01, pixels_per_point()));
}

void PdfPageView::begin_text_selection_drag() {
  select_started_ = true;
  selection_->set_anchor(press_page_point_.page, press_page_point_.point);
}

void PdfPageView::drag_text_selection_to(QPoint position) {
  select_position_ = position;
  // The move only hands over where the pointer is; the selection follows on a worker, the
  // newest position first, so a queued run of moves costs nothing.
  if (const PagePoint spot = page_point_at(QPointF(position), true); spot.page >= 0) {
    selection_->select_to(spot.page, spot.point);
  }
  if (viewport()->rect().contains(position)) {
    select_scroll_timer_.stop();
  } else if (!select_scroll_timer_.isActive()) {
    select_scroll_timer_.start();
  }
}

void PdfPageView::scroll_for_selection_drag() {
  if (drag_ != MouseDrag::Select) {
    select_scroll_timer_.stop();
    return;
  }
  // The further the pointer is past the edge, the faster the pages go by.
  const auto step = [](int position, int extent) {
    const int past = position < 0 ? position : position >= extent ? position - extent + 1 : 0;
    if (past == 0) {
      return 0;
    }
    const int speed = std::clamp(std::abs(past) / 2, 4, 80);
    return past < 0 ? -speed : speed;
  };
  const int dx = step(select_position_.x(), viewport()->width());
  const int dy = step(select_position_.y(), viewport()->height());
  if (dx == 0 && dy == 0) {
    select_scroll_timer_.stop();
    return;
  }
  // scrollContentsBy carries the selection on to what is under the pointer.
  horizontalScrollBar()->setValue(horizontalScrollBar()->value() + dx);
  verticalScrollBar()->setValue(verticalScrollBar()->value() + dy);
}

void PdfPageView::paint_text_selection(QPainter& painter, const PageViewSlot& slot, QPointF origin,
                                       const QRectF& target) {
  const auto* rects = selection_->page_rects(slot.page);
  if (rects == nullptr) {
    return;
  }
  const QRectF window(QPointF(0.0, 0.0), QSizeF(viewport()->size()));
  // One path filled by winding: line pieces that overlap are tinted once. Mapped from page
  // points on every paint, like the find highlights, so nothing is kept in step with the
  // zoom, the rotation or the layout.
  QPainterPath path;
  path.setFillRule(Qt::WindingFill);
  for (const QRectF& rect : *rects) {
    const QRectF mark = page_area_to_content(slot, rect).translated(origin);
    if (mark.intersects(window)) {
      path.addRect(mark);
    }
  }
  if (path.isEmpty()) {
    return;
  }
  QColor tint = theme().pdf_text_selection;
  tint.setAlphaF(static_cast<float>(kTextSelectionOpacity));
  painter.save();
  painter.setClipRect(target);
  painter.fillPath(path, tint);
  painter.restore();
}

bool PdfPageView::has_text_selection() const {
  return !selection_->empty();
}

QString PdfPageView::selected_text() const {
  return selection_->text();
}

void PdfPageView::copy_selection() {
  if (const QString text = selection_->text(); !text.isEmpty()) {
    emit text_copy_requested(text);
  }
}

void PdfPageView::select_all_on_page(int page) {
  if (page >= 0 && page < page_count()) {
    selection_->select_pages(page, page);
  }
}

void PdfPageView::select_all_on_current_pages() {
  if (const auto pages = current_pages(); !pages.empty()) {
    selection_->select_pages(pages.front(), pages.back());
  }
}

void PdfPageView::clear_text_selection() {
  selection_->clear();
}

std::vector<QRectF> PdfPageView::selection_rects_for_testing(int page) const {
  std::vector<QRectF> rects;
  const PageViewSlot* slot = slot_for_page(page);
  const auto* found = selection_->page_rects(page);
  if (slot == nullptr || found == nullptr) {
    return rects;
  }
  for (const QRectF& rect : *found) {
    rects.push_back(page_area_to_content(*slot, rect).translated(content_origin()));
  }
  return rects;
}

QPointF PdfPageView::page_point_for_testing(int page, QPointF viewport_point) const {
  const PageViewSlot* slot = slot_for_page(page);
  return slot != nullptr ? content_to_page_point(*slot, viewport_point - content_origin()) : QPointF();
}

QRectF PdfPageView::page_area_rect_for_testing(int page, const QRectF& area) const {
  const PageViewSlot* slot = slot_for_page(page);
  return slot != nullptr ? page_area_to_content(*slot, area).translated(content_origin()) : QRectF();
}

// --- Links (docs/pdf-viewer.md, "Links") ---

PdfPageView::LinkHit PdfPageView::hit_link(QPointF viewport_point) const {
  const QPointF origin = content_origin();
  const QPointF content = viewport_point - origin;
  for (const auto& slot : layout_.pages) {
    if (!QRectF(slot.rect.x, slot.rect.y, slot.rect.width, slot.rect.height).contains(content)) {
      continue;
    }
    const auto* links = links_->page_links(slot.page);
    if (links == nullptr) {
      return {};
    }
    // Areas are mapped like the find highlights, on every question: nothing to keep in step
    // with the zoom, the rotation or the layout.
    for (const auto& link : *links) {
      const QRectF area = page_area_to_content(slot, link.area);
      if (area.contains(content)) {
        return {&link, area.translated(origin)};
      }
    }
    return {};
  }
  return {};
}

const PdfPageLink* PdfPageView::link_at(QPointF viewport_point) const {
  return hit_link(viewport_point).link;
}

std::vector<QRectF> PdfPageView::link_rects_for_testing(int page) const {
  std::vector<QRectF> rects;
  const PageViewSlot* slot = slot_for_page(page);
  const auto* links = links_->page_links(page);
  if (slot == nullptr || links == nullptr) {
    return rects;
  }
  for (const auto& link : *links) {
    rects.push_back(page_area_to_content(*slot, link.area).translated(content_origin()));
  }
  return rects;
}

QString PdfPageView::link_tip(const PdfPageLink& link) const {
  if (link.internal()) {
    //: Tooltip over a link in the PDF viewer that goes to another page of the same PDF.
    return tr("Page %1").arg(link.target.page + 1);
  }
  QString address = pdf_link_address(link.url);
  if (address.size() > kLinkTipAddressLength) {
    address = address.left(kLinkTipAddressLength) + QStringLiteral("...");
  }
  const QString how = pdf_link_url_opens(link.url)
                          //: Tooltip over a web link in the PDF viewer. %CTRL% becomes Ctrl or Command; keep it.
                          ? resolve_modifier_names(tr("%CTRL%-click to open the link"))
                          : tr("Patchy does not open this kind of link. Right-click to copy its address.");
  return address + QLatin1Char('\n') + how;
}

void PdfPageView::show_link_note(QPoint global_position, const QString& text, const QRectF& link_rect) {
  // An address is the PDF's own text: never let the tooltip read it as rich text.
  const QString shown = Qt::mightBeRichText(text) ? Qt::convertFromPlainText(text) : text;
  // The note goes when the pointer leaves the link.
  QToolTip::showText(global_position, shown, viewport(), link_rect.toAlignedRect());
}

void PdfPageView::update_hover() {
  if (drag_ != MouseDrag::None) {
    return;
  }
  // A hand over a link, an I-beam over text, the arrow anywhere else.
  Hover hover = Hover::None;
  if (hover_position_.has_value()) {
    if (link_at(QPointF(*hover_position_)) != nullptr) {
      hover = Hover::Link;
    } else if (text_under(QPointF(*hover_position_))) {
      hover = Hover::Text;
    }
  }
  if (hover == hover_) {
    return;
  }
  hover_ = hover;
  switch (hover) {
    case Hover::Link:
      viewport()->setCursor(Qt::PointingHandCursor);
      break;
    case Hover::Text:
      viewport()->setCursor(Qt::IBeamCursor);
      break;
    case Hover::None:
      viewport()->unsetCursor();
      break;
  }
}

void PdfPageView::activate_link(const PdfPageLink& link, Qt::KeyboardModifiers modifiers, QPoint global_position) {
  link_click_timer_.restart();
  if (link.internal()) {
    emit jump_requested(link.target);
    return;
  }
  // Qt reads the Command key as Control on macOS, so this is Command+click there.
  if (modifiers.testFlag(Qt::ControlModifier) && pdf_link_url_opens(link.url)) {
    emit url_open_requested(link.url);
    return;
  }
  // A plain click opens nothing: say what does.
  const QPointF local = viewport()->mapFromGlobal(QPointF(global_position));
  const LinkHit hit = hit_link(local);
  show_link_note(global_position, link_tip(link),
                 hit.link != nullptr ? hit.rect : QRectF(local, QSizeF(1.0, 1.0)));
}

bool PdfPageView::viewportEvent(QEvent* event) {
  switch (event->type()) {
    case QEvent::ToolTip: {
      const auto* help = static_cast<QHelpEvent*>(event);
      if (const LinkHit hit = drag_ == MouseDrag::None ? hit_link(QPointF(help->pos())) : LinkHit{};
          hit.link != nullptr) {
        show_link_note(help->globalPos(), link_tip(*hit.link), hit.rect);
      } else {
        QToolTip::hideText();
        event->ignore();
      }
      return true;
    }
    case QEvent::Leave:
      hover_position_.reset();
      update_hover();
      break;
    default:
      break;
  }
  return QAbstractScrollArea::viewportEvent(event);
}

void PdfPageView::contextMenuEvent(QContextMenuEvent* event) {
  const PdfPageLink* found = link_at(QPointF(event->pos()));
  const PagePoint spot = page_point_at(QPointF(event->pos()), false);
  const bool selected = !selection_->empty();
  if (found == nullptr && spot.page < 0 && !selected) {
    QAbstractScrollArea::contextMenuEvent(event);
    return;
  }
  QMenu menu(this);
  menu.setObjectName(QStringLiteral("pdfViewerPageMenu"));
  if (found != nullptr) {
    const PdfPageLink link = *found;
    if (link.internal()) {
      auto* go = menu.addAction(tr("Go to Page %1").arg(link.target.page + 1));
      go->setObjectName(QStringLiteral("pdfViewerLinkGoAction"));
      connect(go, &QAction::triggered, this, [this, link] { emit jump_requested(link.target); });
    } else {
      auto* open = menu.addAction(tr("Open Link"));
      open->setObjectName(QStringLiteral("pdfViewerLinkOpenAction"));
      open->setEnabled(pdf_link_url_opens(link.url));
      connect(open, &QAction::triggered, this, [this, link] { emit url_open_requested(link.url); });
      auto* copy_link = menu.addAction(tr("Copy Link Address"));
      copy_link->setObjectName(QStringLiteral("pdfViewerLinkCopyAction"));
      connect(copy_link, &QAction::triggered, this, [this, link] { emit url_copy_requested(link.url); });
    }
    menu.addSeparator();
  }
  //: PDF viewer, right-click on a page: copies the selected text.
  auto* copy = menu.addAction(tr("Copy"));
  copy->setObjectName(QStringLiteral("pdfViewerCopyAction"));
  copy->setEnabled(selected);
  connect(copy, &QAction::triggered, this, &PdfPageView::copy_selection);
  if (spot.page >= 0) {
    //: PDF viewer, right-click on a page: selects all the text of that page.
    auto* all = menu.addAction(tr("Select All on This Page"));
    all->setObjectName(QStringLiteral("pdfViewerSelectPageAction"));
    // A page read and found without text (a scan) has nothing to select.
    const PdfPageTextAreas* areas = selection_->page_areas(spot.page);
    all->setEnabled(areas == nullptr || areas->has_text());
    connect(all, &QAction::triggered, this, [this, page = spot.page] { select_all_on_page(page); });
    if (areas != nullptr && !areas->has_text()) {
      // A scan: its text can be read on request (docs/pdf-viewer-ocr.md).
      //: PDF viewer, right-click on a page that is an image without text.
      auto* recognize = menu.addAction(tr("Recognize Text on This Page..."));
      recognize->setObjectName(QStringLiteral("pdfViewerRecognizePageAction"));
      connect(recognize, &QAction::triggered, this, [this, page = spot.page] { emit recognize_page_requested(page); });
    }
  }
  menu.exec(event->globalPos());
  event->accept();
}

}  // namespace patchy::ui
