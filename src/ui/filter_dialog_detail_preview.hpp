#pragma once

#include "filters/filter_registry.hpp"
#include "ui/filter_preview_proxy.hpp"
#include "ui/filter_selection.hpp"

#include <QImage>
#include <QPointer>
#include <QTimer>

#include <cstdint>
#include <memory>
#include <optional>

namespace patchy::ui {

class ZoomableImagePreview;

// Makes a direct filter dialog's preview real size at 100% and above (GitHub issue 846). The
// dialog shows a reduced proxy of a large layer in a full-size logical frame, so the zoom
// readout is the canvas's; whenever the view is at 100% or more, this renders the visible
// area (plus a pan margin) from the full-size layer on a worker, debounced, the newest
// request winning, and lays it over the proxy (ZoomableImagePreview::set_detail_image). Below
// 100% the proxy alone shows. Nothing here runs per repaint.
//
// Test properties on the preview: `filterDialogDetailRect` (QRect, document space, of the
// detail shown; empty for none) and `filterDialogDetailReady` (true once the detail shows the
// current settings).
class FilterDialogDetailPreview {
public:
  FilterDialogDetailPreview(ZoomableImagePreview& preview, std::shared_ptr<const PixelBuffer> source,
                            Rect source_bounds, FilterSelection selection,
                            std::shared_ptr<const FilterRegistry> registry);
  ~FilterDialogDetailPreview();
  FilterDialogDetailPreview(const FilterDialogDetailPreview&) = delete;
  FilterDialogDetailPreview& operator=(const FilterDialogDetailPreview&) = delete;

  // The preview's logical frame in source-local full-size pixels: logical (0, 0) is the
  // frame's top left. It follows the reduced result's bounds, which grow with a blur.
  void set_frame(Rect frame);
  void set_invocation(FilterInvocation invocation);
  void set_selection(FilterSelection selection);
  // The view changed (zoom, pan, size).
  void view_changed();
  // Stops every render; the detail stays as it is. The destructor calls it.
  void close();

private:
  struct State;
  void request_now();
  void place_detail();
  void apply(FilterDetailRender rendered, std::uint64_t settings_serial);

  QPointer<ZoomableImagePreview> preview_;
  std::shared_ptr<const PixelBuffer> source_;
  Rect source_bounds_{};
  FilterSelection selection_;
  std::shared_ptr<const FilterRegistry> registry_;
  Rect frame_{};
  std::optional<FilterInvocation> invocation_;
  std::uint64_t settings_serial_{0};
  std::shared_ptr<const FilterRenderResult> full_cache_;
  std::uint64_t full_cache_serial_{0};
  QImage detail_image_;
  Rect detail_rect_{};
  std::uint64_t detail_serial_{0};
  QTimer timer_;
  std::shared_ptr<State> state_;
};

}  // namespace patchy::ui
