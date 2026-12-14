#include "ui/filter_dialog_detail_preview.hpp"

#include "ui/background_workers.hpp"
#include "ui/zoomable_image_preview.hpp"

#include <QCoreApplication>
#include <QRect>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <functional>
#include <utility>

namespace patchy::ui {
namespace {

// Long enough that a run of wheel steps or a slider drag asks once at its end, short enough
// that a pan's new edge fills in at once.
constexpr int kDetailRequestDelayMs = 30;
// At 100% the view is the full-size area it shows; below, the reduced proxy is.
constexpr double kDetailMinimumZoom = 0.999;

}  // namespace

struct FilterDialogDetailPreview::State {
  struct Work {
    std::uint64_t settings_serial{0};
    FilterInvocation invocation;
    FilterSelection selection;
    Rect visible{};
    std::shared_ptr<const FilterRenderResult> full;
  };
  bool closed{false};
  bool in_flight{false};
  // The settings the dialog shows now: a render for older ones stops at its next progress
  // report. A pan keeps the serial, so a long whole-layer render finishes while panning.
  std::atomic<std::uint64_t> live_serial{0};
  std::optional<Work> pending;
  std::function<void(Work)> start;
  std::function<void(FilterDetailRender, std::uint64_t)> apply;
};

FilterDialogDetailPreview::FilterDialogDetailPreview(ZoomableImagePreview& preview,
                                                     std::shared_ptr<const PixelBuffer> source, Rect source_bounds,
                                                     FilterSelection selection,
                                                     std::shared_ptr<const FilterRegistry> registry)
    : preview_(&preview),
      source_(std::move(source)),
      source_bounds_(source_bounds),
      selection_(std::move(selection)),
      registry_(std::move(registry)),
      state_(std::make_shared<State>()) {
  timer_.setSingleShot(true);
  timer_.setInterval(kDetailRequestDelayMs);
  QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] { request_now(); });
  preview.setProperty("filterDialogDetailRect", QRect());
  preview.setProperty("filterDialogDetailReady", false);

  state_->apply = [this](FilterDetailRender rendered, std::uint64_t settings_serial) {
    apply(std::move(rendered), settings_serial);
  };
  // Holds only what the worker needs by value: it may finish after the dialog closed.
  state_->start = [state = std::weak_ptr<State>(state_), source = source_, source_bounds = source_bounds_,
                   registry = registry_](State::Work work) {
    const auto shared = state.lock();
    if (shared == nullptr) {
      return;
    }
    shared->in_flight = true;
    auto* app = QCoreApplication::instance();
    run_tracked_background_worker([shared, app, source, source_bounds, registry, work = std::move(work)]() mutable {
      auto rendered = std::make_shared<FilterDetailRender>();
      auto ok = std::make_shared<bool>(false);
      const auto serial = work.settings_serial;
      FilterProgress progress{[shared, serial](int, int, FilterProgressStage) {
        return shared->live_serial.load(std::memory_order_acquire) == serial;
      }};
      try {
        if (shared->live_serial.load(std::memory_order_acquire) == serial) {
          *rendered = render_filter_detail(*source, source_bounds, work.selection, *registry, work.invocation,
                                           work.visible, std::move(work.full), &progress);
          *ok = true;
        }
      } catch (const std::exception&) {
        // A cancelled or failed detail leaves the reduced preview showing.
      }
      if (app == nullptr) {
        return;
      }
      QMetaObject::invokeMethod(
          app,
          [shared, serial, rendered, ok]() mutable {
            shared->in_flight = false;
            if (!shared->closed && *ok && serial == shared->live_serial.load(std::memory_order_acquire) &&
                shared->apply) {
              shared->apply(std::move(*rendered), serial);
            }
            if (!shared->closed && shared->pending.has_value() && shared->start) {
              auto next = std::move(*shared->pending);
              shared->pending.reset();
              shared->start(std::move(next));
            }
          },
          Qt::QueuedConnection);
    });
  };
}

FilterDialogDetailPreview::~FilterDialogDetailPreview() {
  close();
  if (preview_ != nullptr) {
    preview_->set_view_changed_callback({});
  }
}

void FilterDialogDetailPreview::close() {
  timer_.stop();
  state_->closed = true;
  state_->live_serial.store(0, std::memory_order_release);
  state_->pending.reset();
  state_->start = {};
  state_->apply = {};
}

void FilterDialogDetailPreview::set_frame(Rect frame) {
  frame_ = frame;
  place_detail();
  view_changed();
}

void FilterDialogDetailPreview::set_invocation(FilterInvocation invocation) {
  invocation_ = std::move(invocation);
  state_->live_serial.store(++settings_serial_, std::memory_order_release);
  full_cache_.reset();
  if (preview_ != nullptr) {
    preview_->setProperty("filterDialogDetailReady", false);
  }
  view_changed();
}

void FilterDialogDetailPreview::set_selection(FilterSelection selection) {
  selection_ = std::move(selection);
  state_->live_serial.store(++settings_serial_, std::memory_order_release);
  full_cache_.reset();
  if (preview_ != nullptr) {
    preview_->setProperty("filterDialogDetailReady", false);
  }
  view_changed();
}

void FilterDialogDetailPreview::view_changed() {
  if (!state_->closed) {
    timer_.start();
  }
}

void FilterDialogDetailPreview::request_now() {
  if (state_->closed || preview_ == nullptr) {
    return;
  }
  const auto drop_detail = [this] {
    state_->pending.reset();
    if (!detail_image_.isNull()) {
      detail_image_ = {};
      detail_rect_ = {};
      preview_->set_detail_image({}, {});
      preview_->setProperty("filterDialogDetailRect", QRect());
      preview_->setProperty("filterDialogDetailReady", false);
    }
  };
  if (!invocation_.has_value() || frame_.empty() || preview_->zoom() < kDetailMinimumZoom) {
    drop_detail();
    return;
  }
  const auto logical = preview_->visible_logical_rect();
  if (logical.isEmpty()) {
    return;
  }
  // The visible area in document pixels, inside the frame.
  const auto origin_x = static_cast<std::int64_t>(source_bounds_.x) + frame_.x;
  const auto origin_y = static_cast<std::int64_t>(source_bounds_.y) + frame_.y;
  const auto left = origin_x + static_cast<std::int64_t>(std::floor(logical.left()));
  const auto top = origin_y + static_cast<std::int64_t>(std::floor(logical.top()));
  const auto right = origin_x + static_cast<std::int64_t>(std::ceil(logical.right()));
  const auto bottom = origin_y + static_cast<std::int64_t>(std::ceil(logical.bottom()));
  const QRect frame_rect(static_cast<int>(origin_x), static_cast<int>(origin_y), frame_.width, frame_.height);
  const auto visible =
      QRect(static_cast<int>(left), static_cast<int>(top), static_cast<int>(std::max<std::int64_t>(1, right - left)),
            static_cast<int>(std::max<std::int64_t>(1, bottom - top)))
          .intersected(frame_rect);
  if (visible.isEmpty()) {
    return;
  }
  const QRect shown(detail_rect_.x, detail_rect_.y, detail_rect_.width, detail_rect_.height);
  if (detail_serial_ == settings_serial_ && !detail_image_.isNull() && shown.contains(visible)) {
    return;
  }
  // A quarter of the view more on every side, so a short pan needs no new render.
  const auto wanted = visible
                          .adjusted(-visible.width() / 4, -visible.height() / 4, visible.width() / 4,
                                    visible.height() / 4)
                          .intersected(frame_rect);
  State::Work work;
  work.settings_serial = settings_serial_;
  work.invocation = *invocation_;
  work.selection = selection_;
  work.visible = Rect{wanted.x(), wanted.y(), wanted.width(), wanted.height()};
  if (full_cache_serial_ == settings_serial_) {
    work.full = full_cache_;
  }
  if (state_->in_flight) {
    state_->pending = std::move(work);
    return;
  }
  if (state_->start) {
    state_->start(std::move(work));
  }
}

void FilterDialogDetailPreview::apply(FilterDetailRender rendered, std::uint64_t settings_serial) {
  if (rendered.full != nullptr && settings_serial == settings_serial_) {
    full_cache_ = rendered.full;
    full_cache_serial_ = settings_serial;
    // A pan queued while the whole layer rendered crops from it instead of rendering again.
    if (state_->pending.has_value() && state_->pending->settings_serial == settings_serial &&
        state_->pending->full == nullptr) {
      state_->pending->full = full_cache_;
    }
  }
  if (preview_ == nullptr || preview_->zoom() < kDetailMinimumZoom) {
    return;
  }
  detail_image_ = std::move(rendered.image);
  detail_rect_ = rendered.rect;
  detail_serial_ = settings_serial;
  place_detail();
  preview_->setProperty("filterDialogDetailRect",
                        QRect(detail_rect_.x, detail_rect_.y, detail_rect_.width, detail_rect_.height));
  preview_->setProperty("filterDialogDetailReady", settings_serial == settings_serial_);
}

void FilterDialogDetailPreview::place_detail() {
  if (preview_ == nullptr || detail_image_.isNull()) {
    return;
  }
  const auto x = static_cast<double>(detail_rect_.x) - source_bounds_.x - frame_.x;
  const auto y = static_cast<double>(detail_rect_.y) - source_bounds_.y - frame_.y;
  preview_->set_detail_image(detail_image_, QRectF(x, y, detail_rect_.width, detail_rect_.height));
}

}  // namespace patchy::ui
