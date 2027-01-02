#include "render/light_render.hpp"

#include "core/environment.hpp"
#include "core/splitmix64.hpp"
#include "core/worker_budget.hpp"
#include "render/layer_compositor.hpp"
#include "render/raster_view_context.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>
#include <utility>

namespace patchy {
namespace {

// What a picture is made from: every layer below the one asking, in order, by id and render
// revision (revisions are never reused, core/layer.cpp), with the groups around it.
using PictureKey = std::vector<std::uint64_t>;

std::optional<LightAdjustment> light_of(const Layer& layer) {
  if (layer.kind() != LayerKind::Adjustment) {
    return std::nullopt;
  }
  const auto settings = adjustment_settings_from_layer(layer);
  if (!settings.has_value() || !adjustment_is_light(*settings)) {
    return std::nullopt;
  }
  return settings->brightness_contrast.light;
}

// Whether a layer reads its picture with the settings it has. `light`: in this document Light
// draws at all.
bool reads_picture(const Layer& layer, bool light) {
  if (layer.kind() != LayerKind::Adjustment) {
    return false;
  }
  const auto settings = adjustment_settings_from_layer(layer);
  if (!settings.has_value()) {
    return false;
  }
  if (settings->kind == AdjustmentKind::Clarity) {
    return settings->clarity.has_effect();
  }
  return light && adjustment_is_light(*settings) && light_reads_picture(*settings->brightness_contrast.light);
}

// Every shown layer that reads its picture, from the bottom up, with its key.
void collect(const std::vector<Layer>& layers, bool light, PictureKey& below,
             std::vector<std::pair<LayerId, PictureKey>>& found) {
  for (const auto& layer : layers) {
    below.push_back(layer.id());
    if (!layer.visible()) {
      below.push_back(0);  // draws nothing whatever it holds
      continue;
    }
    if (layer.opacity() > 0.0F && reads_picture(layer, light)) {
      found.emplace_back(layer.id(), below);
    }
    below.push_back(layer.render_revision());
    if (layer.kind() == LayerKind::Group) {
      below.push_back(~std::uint64_t{0});
      collect(layer.children(), light, below, found);
      below.push_back(~std::uint64_t{1});
    }
  }
}

bool any_reads_picture(const std::vector<Layer>& layers, bool light) {
  return std::any_of(layers.begin(), layers.end(), [light](const Layer& layer) {
    return layer.visible() && (layer.kind() == LayerKind::Group ? any_reads_picture(layer.children(), light)
                                                                : reads_picture(layer, light));
  });
}

std::vector<std::pair<LayerId, PictureKey>> wanted_pictures(const Document& document) {
  std::vector<std::pair<LayerId, PictureKey>> found;
  // The cheap question first: nearly every document has no such layer.
  const bool light = document_draws_light(document);
  if (any_reads_picture(document.layers(), light)) {
    PictureKey below{static_cast<std::uint64_t>(document.width()), static_cast<std::uint64_t>(document.height()),
                     static_cast<std::uint64_t>(document.color_state().bit_depth)};
    collect(document.layers(), light, below, found);
  }
  return found;
}

// What the strips of one picture share: the rendered children and the effect masks of styled
// groups, which always cover the whole group. Every other mask is made per strip.
class CaptureMasks final : public render_detail::StyleMaskProvider {
public:
  [[nodiscard]] bool full_domain_allowed(const Layer&, Rect) const override { return false; }
  [[nodiscard]] std::shared_ptr<const render_detail::StyleMaskEntry> fetch(const Layer& layer,
                                                                           render_detail::StyleMaskKind kind,
                                                                           std::uint32_t effect_index, Rect domain, Rect,
                                                                           std::optional<Rect>) override {
    const Key key{layer.id(), static_cast<int>(kind), effect_index, domain.x, domain.y, domain.width, domain.height};
    std::unique_lock lock(mutex_);
    while (true) {
      const auto [entry, inserted] = entries_.try_emplace(key);
      if (inserted) {
        return nullptr;  // the caller makes it and stores it, or stores nothing
      }
      if (entry->second != nullptr) {
        return entry->second;
      }
      stored_.wait(lock);
    }
  }
  void store(const Layer& layer, render_detail::StyleMaskKind kind, std::uint32_t effect_index, Rect domain, Rect,
             std::optional<Rect>, std::shared_ptr<const render_detail::StyleMaskEntry> entry) override {
    const Key key{layer.id(), static_cast<int>(kind), effect_index, domain.x, domain.y, domain.width, domain.height};
    {
      const std::lock_guard lock(mutex_);
      if (entry != nullptr) {
        entries_[key] = std::move(entry);
      } else {
        entries_.erase(key);
      }
    }
    stored_.notify_all();
  }

private:
  using Key = std::tuple<LayerId, int, std::uint32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t>;
  std::mutex mutex_;
  std::condition_variable stored_;
  std::map<Key, std::shared_ptr<const render_detail::StyleMaskEntry>> entries_;
};

std::shared_ptr<const LightPicture> make_picture(const Document& document, LayerId layer) {
  LightPictureBuilder picture(document.width(), document.height());
  const auto& grid = picture.grid();
  // Strips of whole rows of cells, cut by the size of the picture and never by the number of
  // threads: a blurred effect mask may differ by a level with the strip it is made in.
  constexpr int kStrips = 16;
  const auto cells = std::max(1, (grid.rows + kStrips - 1) / kStrips);
  const auto strips = (grid.rows + cells - 1) / cells;
  CaptureMasks masks;
  const auto depth = document.color_state().bit_depth;
  const bool deep = depth != BitDepth::UInt8;
  const auto domain = deep_domain_for(depth);
  const auto read_strip = [&](int index) {
    const Rect rows{0, index * cells * grid.cell, document.width(),
                    std::min(cells * grid.cell, document.height() - index * cells * grid.cell)};
    const render_detail::ScopedRenderDocument scope(document);
    render_detail::LightCapture capture{layer, &picture, rows, domain == DeepDomain::Linear};
    auto* const outer = std::exchange(render_detail::light_capture, &capture);
    const auto composite = [&](auto&& target) {
      render_detail::composite_layers(target, document.layers(), rows, nullptr, false, &masks,
                                      &document.metadata().patterns);
    };
    if (deep) {
      composite(render_detail::DeepCompositeTarget(rows, false, domain));
    } else {
      composite(render_detail::IsolatedClipGroupTarget(rows));
    }
    render_detail::light_capture = outer;
  };
  const auto area = static_cast<std::int64_t>(document.width()) * document.height();
  const auto workers = area < 1'000'000 || environment_variable_is_set("PATCHY_RENDER_SINGLE_THREADED")
                           ? 1
                           : max_blocking_fanout_workers(std::min(strips, hardware_worker_threads()));
  if (workers < 2) {
    for (int index = 0; index < strips; ++index) {
      read_strip(index);
    }
    return picture.finish();
  }
  std::atomic<int> next{0};
  std::vector<std::future<void>> jobs;
  jobs.reserve(static_cast<std::size_t>(workers));
  for (int worker = 0; worker < workers; ++worker) {
    jobs.push_back(std::async(std::launch::async, [&] {
      for (auto index = next.fetch_add(1); index < strips; index = next.fetch_add(1)) {
        read_strip(index);
      }
    }));
  }
  for (auto& job : jobs) {
    job.get();
  }
  return picture.finish();
}

// The last pictures made. The first render that asks makes the picture; the others wait for it.
class PictureCache {
public:
  std::shared_ptr<const LightPicture> get(const Document& document, LayerId layer, const PictureKey& key) {
    std::promise<std::shared_ptr<const LightPicture>> promise;
    std::shared_future<std::shared_ptr<const LightPicture>> waiting;
    {
      const std::lock_guard lock(mutex_);
      const auto found =
          std::find_if(entries_.begin(), entries_.end(), [&key](const auto& entry) { return entry.first == key; });
      if (found != entries_.end()) {
        entries_.splice(entries_.begin(), entries_, found);
        waiting = found->second;
      } else {
        entries_.emplace_front(key, promise.get_future().share());
        if (entries_.size() > kPictures) {
          entries_.pop_back();
        }
      }
    }
    if (waiting.valid()) {
      return waiting.get();
    }
    try {
      auto picture = make_picture(document, layer);
      promise.set_value(picture);
      return picture;
    } catch (...) {
      promise.set_exception(std::current_exception());
      const std::lock_guard lock(mutex_);
      std::erase_if(entries_, [&key](const auto& entry) { return entry.first == key; });
      throw;
    }
  }

private:
  static constexpr std::size_t kPictures = 24;  // about half a megabyte each
  std::mutex mutex_;
  std::list<std::pair<PictureKey, std::shared_future<std::shared_ptr<const LightPicture>>>> entries_;
};
PictureCache& picture_cache() {
  static PictureCache cache;
  return cache;
}

// Settings worked out for a picture: every strip and patch of a render shares one.
class TransferCache {
public:
  std::shared_ptr<const LightTransfer> get(const LightAdjustment& settings, const std::shared_ptr<const LightPicture>& picture) {
    const std::lock_guard lock(mutex_);
    const auto found = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& entry) {
      return entry.settings == settings && entry.picture == picture;
    });
    if (found != entries_.end()) {
      entries_.splice(entries_.begin(), entries_, found);
      return found->transfer;
    }
    entries_.push_front({settings, picture, std::make_shared<const LightTransfer>(settings, picture.get())});
    if (entries_.size() > kTransfers) {
      entries_.pop_back();
    }
    return entries_.front().transfer;
  }

private:
  struct Entry {
    LightAdjustment settings;
    std::shared_ptr<const LightPicture> picture;
    std::shared_ptr<const LightTransfer> transfer;
  };
  static constexpr std::size_t kTransfers = 16;
  std::mutex mutex_;
  std::list<Entry> entries_;
};
TransferCache& transfer_cache() {
  static TransferCache cache;
  return cache;
}

std::shared_ptr<const LightPicture> picture_in(const LightPictureSet* set, LayerId layer) {
  if (set != nullptr) {
    for (const auto& [id, picture] : set->pictures) {
      if (id == layer) {
        return picture;
      }
    }
  }
  return nullptr;
}

// The picture of one layer of `document`.
std::shared_ptr<const LightPicture> picture_for(const Document& document, LayerId layer) {
  if (auto held = picture_in(document.held_light_pictures().get(), layer); held != nullptr) {
    return held;
  }
  for (const auto& [id, key] : wanted_pictures(document)) {
    if (id == layer) {
      return picture_cache().get(document, layer, key);
    }
  }
  return nullptr;
}

// The picture of one layer for the composite running on this thread. The sharp vector view
// draws scratch layers of its own and carries the document's pictures.
std::shared_ptr<const LightPicture> current_picture(LayerId layer) {
  if (const auto* view = render_detail::raster_view_context; view != nullptr && view->grain_view.has_value()) {
    return picture_in(view->light_pictures.get(), layer);
  }
  const auto* document = render_detail::render_document;
  return document != nullptr ? picture_for(*document, layer) : nullptr;
}

}  // namespace

bool document_draws_light(const Document& document) noexcept {
  const auto depth = document.color_state().bit_depth;
  return (depth == BitDepth::UInt8 || depth == BitDepth::UInt16) && document.format().color_mode == ColorMode::RGB;
}

bool document_has_light_layer(const Document& document) {
  const auto inside = [](const auto& self, const std::vector<Layer>& layers) -> bool {
    return std::any_of(layers.begin(), layers.end(), [&self](const Layer& layer) {
      return light_of(layer).has_value() || self(self, layer.children());
    });
  };
  return inside(inside, document.layers());
}

std::shared_ptr<const LightPictureSet> light_pictures(const Document& document) {
  const auto wanted = wanted_pictures(document);
  if (wanted.empty()) {
    return nullptr;
  }
  auto set = std::make_shared<LightPictureSet>();
  for (const auto& [id, key] : wanted) {
    auto picture = picture_in(document.held_light_pictures().get(), id);
    set->pictures.emplace_back(id, picture != nullptr ? std::move(picture) : picture_cache().get(document, id, key));
  }
  return set;
}

std::uint64_t light_picture_state(const Document& document) {
  std::uint64_t state = 0;
  for (const auto& [id, key] : wanted_pictures(document)) {
    state = splitmix64(state ^ id);
    for (const auto value : key) {
      state = splitmix64(state ^ value);
    }
    state |= 1U;
  }
  return state;
}

namespace render_detail {

bool light_capture_inside(const Layer& group) {
  const auto inside = [](const auto& self, const Layer& parent) -> bool {
    return std::any_of(parent.children().begin(), parent.children().end(), [&self](const Layer& child) {
      return child.id() == light_capture->layer || self(self, child);
    });
  };
  return light_capture != nullptr && light_capture->paused == 0 && !light_capture->done && inside(inside, group);
}

std::uint64_t light_pictures_inside(const Layer& group) {
  std::uint64_t name = 0;
  const bool light = render_document == nullptr || document_draws_light(*render_document);
  const auto add = [&name, light](const auto& self, const Layer& parent) -> void {
    for (const auto& child : parent.children()) {
      if (!child.visible()) {
        continue;
      }
      if (reads_picture(child, light)) {
        const auto picture = current_picture(child.id());
        name = splitmix64(name ^ (picture != nullptr ? picture->serial() : 0U)) | 1U;
      }
      self(self, child);
    }
  };
  add(add, group);
  return name;
}

PicturePlace::PicturePlace(LayerId layer) : picture(current_picture(layer)) {
  if (raster_view_context != nullptr && raster_view_context->grain_view.has_value()) {
    const auto& view = *raster_view_context->grain_view;
    scale = 1.0 / view.scale;
    offset_x = -view.offset_x * scale;
    offset_y = -view.offset_y * scale;
  }
  const auto* document = render_document;
  if (const auto& reduction = document != nullptr ? document->preview_reduction() : std::nullopt;
      scale == 1.0 && reduction.has_value() && picture != nullptr && picture->grid().width == reduction->width &&
      picture->grid().height == reduction->height) {
    scale = static_cast<double>(std::int64_t{1} << reduction->level);
  }
}

LightRows::LightRows(const LightAdjustment& settings, LayerId layer, Rect rect) : rect_(rect) {
  const bool view = raster_view_context != nullptr && raster_view_context->grain_view.has_value();
  if (!view && (render_document == nullptr || !document_draws_light(*render_document))) {
    return;
  }
  if (light_reads_picture(settings)) {
    place_.emplace(layer);
  }
  transfer_ = transfer_cache().get(settings, place_.has_value() ? place_->picture : nullptr);
  values_.resize(static_cast<std::size_t>(std::max(0, rect.width)));
}

std::span<const LightMaskAt> LightRows::row(std::int32_t y) {
  if (place_.has_value() && place_->picture != nullptr && transfer_->uses_mask()) {
    place_->picture->mask_row(place_->x(rect_.x), place_->scale, place_->y(y), values_);
  }
  return values_;
}

ClarityRows::ClarityRows(const ClarityAdjustment& settings, LayerId layer, Rect rect)
    : rect_(rect), place_(layer), transfer_(settings), values_(static_cast<std::size_t>(std::max(0, rect.width))) {}

std::span<const LightMaskAt> ClarityRows::row(std::int32_t y) {
  place_.picture->surround_row(place_.x(rect_.x), place_.scale, place_.y(y), values_);
  return values_;
}

}  // namespace render_detail
}  // namespace patchy
