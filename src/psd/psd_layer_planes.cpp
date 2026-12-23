// Parallel decoding of a PSD/PSB layer section's channel image data. The walk over the
// channels, with every check a damaged file can fail, stays serial and in file order; what
// runs on workers is unpacking bytes and writing pixels (docs/performance-psd-open.md).

#include "psd/psd_layer_planes.hpp"

#include "color/color_management.hpp"
#include "core/pixel_depth.hpp"
#include "psd/psd_descriptor.hpp"
#include "support/decode_budget.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace patchy::psd {

namespace {

// Where a channel's plane goes: color planes 0 to 3, transparency, the two masks, or
// nowhere (a channel no layer shows is still decoded for its damaged rows).
constexpr std::size_t kSlotAlpha = 4;
constexpr std::size_t kSlotUserMask = 5;
constexpr std::size_t kSlotRealUserMask = 6;
constexpr std::size_t kSlotNone = 7;
constexpr std::size_t kColorSlots = 4;
constexpr std::size_t kPixelSlots = 5;
constexpr std::size_t kNoChannel = std::numeric_limits<std::size_t>::max();

// Output bytes per row task: rows of one layer that fit a core's cache together.
constexpr std::size_t kTaskBytes = 1U << 20U;
// A layer this small is one task: splitting it costs more than it saves.
constexpr std::size_t kWholeLayerBytes = 1U << 19U;
// Inflated zip planes held at once over all layers being decoded. RLE and raw rows go
// straight to the layer's own buffers and need no such planes.
constexpr std::size_t kMaxInflatedBytes = sizeof(std::size_t) >= 8 ? std::size_t{256} << 20U : std::size_t{64} << 20U;

struct ChannelPlan {
  std::size_t slot{kSlotNone};
  bool color{false};
  std::uint16_t compression{kCompressionRaw};
  std::span<const std::uint8_t> payload;
  std::int32_t width{0};
  std::int32_t height{0};
  std::size_t row_bytes{0};
};

struct RecordPlan {
  const LayerRecord* record{nullptr};
  std::int32_t width{0};
  std::int32_t height{0};
  bool has_color{false};
  bool has_alpha{false};
  std::vector<ChannelPlan> channels;
  std::size_t damaged_rows{0};
  std::size_t decoded_bytes{0};
  std::size_t inflated_bytes{0};
};

struct ChannelState {
  bool usable{false};
  std::vector<std::size_t> row_starts;   // RLE: height + 1 offsets into the payload
  std::vector<std::uint8_t> inflated;    // zip
};

struct LayerJob {
  std::vector<ChannelState> channels;
  // The channel each slot shows: the last one that decoded.
  std::array<std::size_t, kSlotNone> shown{kNoChannel, kNoChannel, kNoChannel, kNoChannel,
                                           kNoChannel, kNoChannel, kNoChannel};
  DecodedLayerPlanes result;
  // Taken once from the buffers in `result`, before any row task starts.
  std::uint8_t* pixels{nullptr};
  std::uint8_t* native_pixels{nullptr};
  std::array<std::uint8_t*, kColorSlots> source_planes{};
  std::uint8_t* mask{nullptr};
  std::uint8_t* real_user_mask{nullptr};
  std::atomic<std::size_t> damaged_rows{0};
  // Guarded by the decoder's mutex.
  std::size_t pending_tasks{0};
  bool inflating{false};
  bool done{false};
  std::exception_ptr failure;
};

enum class TaskKind : std::uint8_t { Inflate, PixelRows, MaskRows };

struct Task {
  std::size_t layer{0};
  TaskKind kind{TaskKind::PixelRows};
  std::size_t index{0};  // Inflate: the channel; MaskRows: the slot
  std::int32_t begin{0};
  std::int32_t end{0};
};

[[nodiscard]] bool is_zip(std::uint16_t compression) noexcept {
  return compression == kCompressionZip || compression == kCompressionZipPrediction;
}

[[nodiscard]] std::size_t channel_slot(std::uint16_t id, const LayerRecord& record, std::uint16_t color_mode) noexcept {
  if (id == kChannelTransparency) {
    return kSlotAlpha;
  }
  if (id == kChannelUserMask) {
    return record.mask.has_value() ? kSlotUserMask : kSlotNone;
  }
  if (id == kChannelRealUserMask) {
    return kSlotRealUserMask;
  }
  return is_source_color_channel(id, color_mode) ? static_cast<std::size_t>(id) : kSlotNone;
}

[[nodiscard]] PixelFormat layer_format(const RecordPlan& plan) noexcept {
  return plan.has_alpha || !plan.has_color ? PixelFormat::rgba8() : PixelFormat::rgb8();
}

// One plane's row into one component of an interleaved 8-bit row.
void write_component(std::uint8_t* out, std::size_t channels, const std::uint8_t* in, std::size_t count) noexcept {
  for (std::size_t x = 0; x < count; ++x) {
    out[x * channels] = in[x];
  }
}

void write_rgb(std::uint8_t* out, std::size_t channels, const std::uint8_t* red, const std::uint8_t* green,
               const std::uint8_t* blue, std::size_t count) noexcept {
  for (std::size_t x = 0; x < count; ++x) {
    out[x * channels] = red[x];
    out[x * channels + 1U] = green[x];
    out[x * channels + 2U] = blue[x];
  }
}

void write_rgba(std::uint8_t* out, const std::uint8_t* red, const std::uint8_t* green, const std::uint8_t* blue,
                const std::uint8_t* alpha, std::size_t count) noexcept {
  for (std::size_t x = 0; x < count; ++x) {
    out[x * 4U] = red[x];
    out[x * 4U + 1U] = green[x];
    out[x * 4U + 2U] = blue[x];
    out[x * 4U + 3U] = alpha[x];
  }
}

}  // namespace

bool layer_planes_native_color(const LayerPlaneFormat& format) noexcept {
  return format.native_depth && (format.depth == 16 || format.color_mode == kColorModeRgb ||
                                 (is_grayscale_color_mode(format.color_mode) && format.colors->gray_icc == nullptr));
}

bool layer_planes_keep_source_color(const LayerPlaneFormat& format) noexcept {
  return (format.depth == 8 || (layer_planes_native_color(format) && format.depth == 16)) &&
         (is_cmyk_color_mode(format.color_mode) || is_lab_color_mode(format.color_mode) ||
          format.color_mode == kColorModeGrayscale || format.color_mode == kColorModeDuotone);
}

struct LayerPlaneDecoder::Impl {
  explicit Impl(const LayerPlaneFormat& section_format)
      : format(section_format),
        cmyk(is_cmyk_color_mode(format.color_mode)),
        gray(is_grayscale_color_mode(format.color_mode)),
        lab(is_lab_color_mode(format.color_mode)),
        native_color(layer_planes_native_color(format)),
        // 16-bit CMYK, Lab and profiled gray convert to RGB from the file's own samples.
        convert_native(native_color && format.depth == 16 &&
                       (cmyk || lab || (gray && format.colors->gray_icc != nullptr))),
        keep_source(layer_planes_keep_source_color(format)),
        sample_bytes(std::max<std::size_t>(1U, static_cast<std::size_t>(format.depth / 8U))) {
    if (gray) {
      gray_table = gray_display_table(format.colors->gray_icc);
      if (format.colors->duotone_colors != nullptr) {
        for (std::size_t value = 0; value < 256U; ++value) {
          const auto color = (*format.colors->duotone_colors)[value];
          gray_table[value * 3U] = color.red;
          gray_table[value * 3U + 1U] = color.green;
          gray_table[value * 3U + 2U] = color.blue;
        }
      }
    }
    if (convert_native && lab) {
      lab_transform = LabToRgbTransform::create();
      if (!lab_transform.has_value()) {
        throw std::bad_alloc{};
      }
    }
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  ~Impl() {
    {
      const std::lock_guard lock(mutex);
      stopping = true;
      tasks.clear();
    }
    changed.notify_all();
    for (auto& thread : threads) {
      thread.join();
    }
  }

  // The serial walk: which channels exist, where their bytes are, and every reason to
  // refuse the file. A record that throws ends the walk; take() rethrows at that record, so
  // whatever an earlier record reports comes first.
  void plan(BigEndianReader& reader, std::span<const LayerRecord> records) {
    plans.reserve(records.size());
    try {
      DecodeAllowance unbacked_planes;
      for (const auto& record : records) {
        plans.push_back(plan_record(reader, record, unbacked_planes));
      }
    } catch (...) {
      plan_failure = std::current_exception();
    }
    jobs = std::vector<LayerJob>(plans.size());
  }

  void launch() {
    std::size_t decoded_bytes = 0;
    for (const auto& plan : plans) {
      decoded_bytes += plan.decoded_bytes;
    }
    const auto workers = psd_decode_workers(decoded_bytes);
    if (workers < 2) {
      return;
    }
    threads.reserve(static_cast<std::size_t>(workers - 1));
    try {
      for (int i = 1; i < workers; ++i) {
        threads.emplace_back([this] { work(); });
      }
    } catch (const std::system_error&) {
      // The threads that did start, and the caller, do all of it.
    }
  }

  DecodedLayerPlanes take(std::size_t index) {
    if (index >= plans.size() && plan_failure) {
      std::rethrow_exception(plan_failure);
    }
    auto& job = jobs.at(index);
    std::unique_lock lock(mutex);
    while (!job.done) {
      if (!run_next(lock, index)) {
        changed.wait(lock);
      }
    }
    if (job.failure) {
      std::rethrow_exception(job.failure);
    }
    auto result = std::move(job.result);
    result.damaged_rows = plans[index].damaged_rows + job.damaged_rows.load();
    return result;
  }

private:
  RecordPlan plan_record(BigEndianReader& reader, const LayerRecord& record, DecodeAllowance& unbacked_planes) const {
    RecordPlan plan;
    plan.record = &record;
    plan.width = std::max(0, record.bounds.width);
    plan.height = std::max(0, record.bounds.height);
    // Layer planes are allocated from record rectangles, so each one must be something its
    // own channel data can describe (docs/psd-reader-hardening.md, "Decode budget").
    // Rectangles with no data behind them (old empty layers write zero-length channels)
    // share one allowance across the whole layer section.
    const auto channel_describes = [this](std::int32_t width, std::int32_t height, std::uint64_t payload_bytes) {
      return checked_decode_bytes(width, height, sample_bytes, payload_bytes, kMaxDecodeExpansion, /*allowance*/ 0U)
          .has_value();
    };
    const auto plane_bytes = checked_decode_bytes(plan.width, plan.height, sample_bytes, 0U, kMaxDecodeExpansion,
                                                  std::numeric_limits<std::uint64_t>::max());
    // Declared lengths are only evidence when the file holds them (the channel loop below
    // rejects the same files later, but after counting them as evidence).
    std::uint64_t declared_bytes = 0;
    for (const auto channel : record.channels) {
      declared_bytes += std::min<std::uint64_t>(channel.length, std::uint64_t{1} << 62U);
      if (declared_bytes > reader.remaining()) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
      }
    }
    const bool backed = std::any_of(record.channels.begin(), record.channels.end(), [&](LayerChannelInfo channel) {
      return channel.id != kChannelUserMask && channel.id != kChannelRealUserMask && channel.length >= 2U &&
             channel_describes(plan.width, plan.height, channel.length - 2U);
    });
    if (!plane_bytes.has_value() || (!backed && !unbacked_planes.charge(*plane_bytes))) {
      // The data for this rectangle is not in the file: the same message as a short channel.
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
    }
    plan.has_color = std::any_of(record.channels.begin(), record.channels.end(), [this](LayerChannelInfo channel) {
      return is_source_color_channel(channel.id, format.color_mode);
    });
    plan.has_alpha = std::any_of(record.channels.begin(), record.channels.end(), [](LayerChannelInfo channel) {
      return channel.id == kChannelTransparency;
    });

    for (const auto channel : record.channels) {
      if (channel.length == 0) {
        // Old Photoshop writes zero-length channel data (no compression marker at
        // all) for empty layers; treat it as an empty channel.
        continue;
      }
      if (channel.length < 2) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid PSD layer channel length"));
      }
      if (channel.length > reader.remaining()) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
      }
      BigEndianReader channel_reader(reader.read_span(static_cast<std::size_t>(channel.length)));
      const auto compression = channel_reader.read_u16();
      const bool real_user_mask = channel.id == kChannelRealUserMask;
      if (real_user_mask && !(record.mask.has_value() && record.mask->real_user_mask.has_value())) {
        // A -3 plane without the real-mask rect that sizes it cannot be
        // decoded; skip its declared bytes exactly.
        continue;
      }
      if (compression != kCompressionRaw && compression != kCompressionRle && !is_zip(compression)) {
        continue;
      }
      ChannelPlan planned;
      planned.slot = channel_slot(channel.id, record, format.color_mode);
      planned.color = is_source_color_channel(channel.id, format.color_mode);
      planned.compression = compression;
      planned.payload = channel_reader.read_span(channel_reader.remaining());
      const auto* mask_bounds = real_user_mask                    ? &record.mask->real_user_mask->bounds
                                : planned.slot == kSlotUserMask ? &record.mask->bounds
                                                                : nullptr;
      planned.width = mask_bounds != nullptr ? std::max(0, mask_bounds->width) : plan.width;
      planned.height = mask_bounds != nullptr ? std::max(0, mask_bounds->height) : plan.height;
      if (!channel_describes(planned.width, planned.height, planned.payload.size())) {
        // No encoder writes this little data for this plane; decoding it would only size
        // a buffer from the rectangle. Skip it like any other undecodable channel.
        plan.damaged_rows += static_cast<std::size_t>(planned.height);
        continue;
      }
      planned.row_bytes = static_cast<std::size_t>(planned.width) * sample_bytes;
      const auto channel_bytes = planned.row_bytes * static_cast<std::size_t>(planned.height);
      if (compression == kCompressionRaw && planned.payload.size() < channel_bytes) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
      }
      plan.decoded_bytes += channel_bytes;
      plan.inflated_bytes += is_zip(compression) ? channel_bytes : 0U;
      plan.channels.push_back(planned);
    }
    return plan;
  }

  void work() {
    std::unique_lock lock(mutex);
    while (!stopping) {
      if (!run_next(lock, std::nullopt)) {
        changed.wait(lock);
      }
    }
  }

  // Runs one task, or starts the next layer; false when neither can happen right now.
  // `wanted` is the layer the caller cannot go on without: it starts whatever is in flight.
  bool run_next(std::unique_lock<std::mutex>& lock, std::optional<std::size_t> wanted) {
    if (!tasks.empty()) {
      const auto task = tasks.front();
      tasks.pop_front();
      lock.unlock();
      try {
        run(task);
      } catch (...) {
        fail(task.layer, std::current_exception());
      }
      finish_task(task.layer);
      lock.lock();
      return true;
    }
    if (next_layer >= plans.size()) {
      return false;
    }
    const auto inflated = plans[next_layer].inflated_bytes;
    const auto room = kMaxInflatedBytes - std::min(kMaxInflatedBytes, inflated_in_flight);
    if (inflated != 0 && inflated_in_flight != 0 && inflated > room &&
        !(wanted.has_value() && *wanted >= next_layer)) {
      return false;
    }
    const auto layer = next_layer++;
    inflated_in_flight += inflated;
    lock.unlock();
    start_layer(layer);
    lock.lock();
    return true;
  }

  void start_layer(std::size_t layer) {
    const auto& plan = plans[layer];
    auto& job = jobs[layer];
    std::vector<Task> next;
    try {
      locate_rows(layer);
      if (plan.decoded_bytes <= kWholeLayerBytes) {
        for (std::size_t channel = 0; channel < plan.channels.size(); ++channel) {
          if (is_zip(plan.channels[channel].compression)) {
            inflate(layer, channel);
          }
        }
        allocate(layer);
        for (const auto& task : row_tasks(layer)) {
          run(task);
        }
      } else if (plan.inflated_bytes != 0) {
        for (std::size_t channel = 0; channel < plan.channels.size(); ++channel) {
          if (is_zip(plan.channels[channel].compression)) {
            next.push_back({layer, TaskKind::Inflate, channel, 0, 0});
          }
        }
        job.inflating = true;
      } else {
        allocate(layer);
        next = row_tasks(layer);
      }
    } catch (...) {
      fail(layer, std::current_exception());
      next.clear();
    }
    publish(layer, next);
  }

  void finish_task(std::size_t layer) {
    auto& job = jobs[layer];
    {
      const std::lock_guard lock(mutex);
      if (--job.pending_tasks != 0) {
        return;
      }
    }
    // Nothing else touches the job now: its tasks are done and its caller waits for `done`.
    std::vector<Task> next;
    if (std::exchange(job.inflating, false) && !job.failure) {
      try {
        allocate(layer);
        next = row_tasks(layer);
      } catch (...) {
        fail(layer, std::current_exception());
        next.clear();
      }
    }
    publish(layer, next);
  }

  // Queues a layer's next tasks, or marks it finished when there are none.
  void publish(std::size_t layer, const std::vector<Task>& next) {
    auto& job = jobs[layer];
    std::vector<ChannelState> finished;  // freed after the lock
    {
      const std::lock_guard lock(mutex);
      bool queued = !next.empty();
      if (queued) {
        try {
          tasks.insert(tasks.end(), next.begin(), next.end());
          job.pending_tasks = next.size();
        } catch (...) {
          job.failure = std::current_exception();
          queued = false;
        }
      }
      if (!queued) {
        job.done = true;
        inflated_in_flight -= plans[layer].inflated_bytes;
        finished.swap(job.channels);
      }
    }
    changed.notify_all();
  }

  void fail(std::size_t layer, std::exception_ptr failure) {
    const std::lock_guard lock(mutex);
    if (!jobs[layer].failure) {
      jobs[layer].failure = std::move(failure);
    }
  }

  void run(const Task& task) {
    switch (task.kind) {
      case TaskKind::Inflate:
        inflate(task.layer, task.index);
        break;
      case TaskKind::PixelRows:
        decode_pixel_rows(task.layer, task.begin, task.end);
        break;
      case TaskKind::MaskRows:
        decode_mask_rows(task.layer, task.index, task.begin, task.end);
        break;
    }
  }

  // Where each RLE row starts. A table or a row that runs past the channel's data leaves the
  // whole channel out, and its rows count as damaged on top of the bad ones before it.
  void locate_rows(std::size_t layer) {
    const auto& plan = plans[layer];
    auto& job = jobs[layer];
    job.channels.resize(plan.channels.size());
    const std::size_t count_bytes = format.large_document ? 4U : 2U;
    for (std::size_t index = 0; index < plan.channels.size(); ++index) {
      const auto& channel = plan.channels[index];
      auto& state = job.channels[index];
      if (channel.compression != kCompressionRle) {
        state.usable = channel.compression == kCompressionRaw;
        continue;
      }
      const auto height = static_cast<std::size_t>(channel.height);
      if (channel.payload.size() / count_bytes < height) {
        job.damaged_rows += height;
        continue;
      }
      state.row_starts.resize(height + 1U);
      const auto* counts = channel.payload.data();
      std::size_t offset = height * count_bytes;
      state.usable = true;
      for (std::size_t y = 0; y < height; ++y) {
        const auto* count = counts + y * count_bytes;
        std::size_t length = 0;
        for (std::size_t byte = 0; byte < count_bytes; ++byte) {
          length = (length << 8U) | count[byte];
        }
        state.row_starts[y] = offset;
        if (length > channel.payload.size() - offset) {
          std::vector<std::uint8_t> row(channel.row_bytes);
          std::size_t damaged = height;
          for (std::size_t before = 0; before < y; ++before) {
            damaged += decode_row(channel, state, before, row.data());
          }
          job.damaged_rows += damaged;
          state.usable = false;
          break;
        }
        offset += length;
      }
      state.row_starts[height] = offset;
    }
  }

  void inflate(std::size_t layer, std::size_t index) {
    const auto& channel = plans[layer].channels[index];
    auto& job = jobs[layer];
    auto& state = job.channels[index];
    try {
      BigEndianReader payload(channel.payload);
      state.inflated = read_channel_samples(payload, channel.compression, channel.width, channel.height,
                                            format.large_document,
                                            ChannelDecodeInfo{format.depth, channel.color, channel.payload.size()});
      state.usable = true;
    } catch (const std::runtime_error&) {
      job.damaged_rows += static_cast<std::size_t>(channel.height);
    }
  }

  // Every channel is known good or bad here: pick what each slot shows and make the layer's
  // buffers, detached on this one thread before row tasks write to them.
  void allocate(std::size_t layer) {
    const auto& plan = plans[layer];
    auto& job = jobs[layer];
    for (std::size_t index = 0; index < plan.channels.size(); ++index) {
      if (job.channels[index].usable && plan.channels[index].slot != kSlotNone) {
        job.shown[plan.channels[index].slot] = index;
      }
    }
    const auto pixel_count = static_cast<std::size_t>(plan.width) * static_cast<std::size_t>(plan.height);
    const auto pixel_format = layer_format(plan);
    const auto missing = [&job](std::size_t slot) { return job.shown[slot] == kNoChannel; };
    // Only the decisions about a text layer's preview read the 8-bit copy of a native layer.
    if (!native_color || plan.record->text.has_value()) {
      job.result.pixels = PixelBuffer(plan.width, plan.height, pixel_format);
      const auto data = job.result.pixels.data();
      job.pixels = data.data();
      if (plan.has_alpha && missing(kSlotAlpha)) {
        for (std::size_t offset = 3; offset < data.size(); offset += 4U) {
          data[offset] = 255;
        }
      }
    }
    const auto native_depth = format.depth == 32 ? BitDepth::Float32 : BitDepth::UInt16;
    if (native_color) {
      job.result.native_pixels = PixelBuffer(plan.width, plan.height, with_bit_depth(pixel_format, native_depth));
      const auto data = job.result.native_pixels.data();
      job.native_pixels = data.data();
      const bool missing_color = !convert_native && (missing(0) || (!gray && (missing(1) || missing(2))));
      if (plan.has_alpha && (missing_color || missing(kSlotAlpha))) {
        // A plane that did not decode reads as full scale.
        if (native_depth == BitDepth::UInt16) {
          std::fill(data.begin(), data.end(), std::uint8_t{0xFF});
        } else {
          const float full = 1.0F;
          for (std::size_t offset = 0; offset < data.size(); offset += sizeof(full)) {
            std::memcpy(data.data() + offset, &full, sizeof(full));
          }
        }
      }
    }
    if (keep_source) {
      for (std::size_t slot = 0; slot < kColorSlots; ++slot) {
        if (!missing(slot)) {
          job.result.source_color_planes[slot].resize(pixel_count * sample_bytes);
          job.source_planes[slot] = job.result.source_color_planes[slot].data();
        }
      }
    }
    const auto mask_format =
        format.native_depth ? with_bit_depth(PixelFormat::gray8(), native_depth) : PixelFormat::gray8();
    if (!missing(kSlotUserMask)) {
      const auto& channel = plan.channels[job.shown[kSlotUserMask]];
      const auto& mask = *plan.record->mask;
      job.result.mask = LayerMask{mask.bounds, PixelBuffer(channel.width, channel.height, mask_format),
                                  mask.default_color, mask.disabled};
      job.mask = job.result.mask->pixels.data().data();
    }
    if (!missing(kSlotRealUserMask)) {
      // The raster mask the user painted, stored beside the combined rendered -2 plane when
      // the layer also has a parameterized vector mask. A zero-area real mask still exists:
      // its default color supplies all coverage (for example a Photoshop Reveal All mask
      // with no paint).
      const auto& channel = plan.channels[job.shown[kSlotRealUserMask]];
      const auto& mask = *plan.record->mask->real_user_mask;
      job.result.real_user_mask = LayerMask{mask.bounds, PixelBuffer(channel.width, channel.height, mask_format),
                                            mask.default_color, mask.disabled};
      job.real_user_mask = job.result.real_user_mask->pixels.data().data();
    }
  }

  [[nodiscard]] std::vector<Task> row_tasks(std::size_t layer) const {
    const auto& plan = plans[layer];
    std::vector<Task> result;
    const auto split = [&](TaskKind kind, std::size_t index, std::int32_t height, std::size_t row_bytes) {
      const auto rows = static_cast<std::int32_t>(
          std::clamp<std::size_t>(kTaskBytes / std::max<std::size_t>(1U, row_bytes), 1U, std::size_t{1} << 20U));
      for (std::int32_t y = 0; y < height; y += std::min(rows, height - y)) {
        result.push_back({layer, kind, index, y, y + std::min(rows, height - y)});
      }
    };
    std::size_t pixel_row_bytes = 0;
    std::array<const ChannelPlan*, 2> masks{};
    for (const auto& channel : plan.channels) {
      if (channel.slot == kSlotUserMask || channel.slot == kSlotRealUserMask) {
        masks[channel.slot - kSlotUserMask] = &channel;
      } else {
        pixel_row_bytes += channel.row_bytes;
      }
    }
    // CMYK converts even with no plane decoded, so this does not depend on the channels.
    split(TaskKind::PixelRows, 0, plan.height,
          std::max(pixel_row_bytes, static_cast<std::size_t>(plan.width) * sample_bytes * 4U));
    for (std::size_t i = 0; i < masks.size(); ++i) {
      if (masks[i] != nullptr) {
        split(TaskKind::MaskRows, kSlotUserMask + i, masks[i]->height, masks[i]->row_bytes);
      }
    }
    return result;
  }

  // One RLE row into `out`; 1 when it was damaged.
  [[nodiscard]] static std::size_t decode_row(const ChannelPlan& channel, const ChannelState& state, std::size_t y,
                                              std::uint8_t* out) noexcept {
    const auto begin = state.row_starts[y];
    return decode_packbits_scanline_into(channel.payload.subspan(begin, state.row_starts[y + 1U] - begin),
                                         std::span<std::uint8_t>(out, channel.row_bytes))
               ? 1U
               : 0U;
  }

  // The file's samples of one row: decoded into `scratch`, or where they already are.
  [[nodiscard]] static const std::uint8_t* row_samples(const ChannelPlan& channel, const ChannelState& state,
                                                       std::size_t y, std::uint8_t* scratch,
                                                       std::size_t& damaged) noexcept {
    if (channel.compression == kCompressionRle) {
      damaged += decode_row(channel, state, y, scratch);
      return scratch;
    }
    const auto* plane = is_zip(channel.compression) ? state.inflated.data() : channel.payload.data();
    return plane + y * channel.row_bytes;
  }

  void decode_mask_rows(std::size_t layer, std::size_t slot, std::int32_t begin, std::int32_t end) {
    const auto& plan = plans[layer];
    auto& job = jobs[layer];
    auto* out = slot == kSlotUserMask ? job.mask : job.real_user_mask;
    std::vector<std::uint8_t> scratch;
    std::size_t damaged = 0;
    for (std::size_t index = 0; index < plan.channels.size(); ++index) {
      const auto& channel = plan.channels[index];
      const auto& state = job.channels[index];
      const bool shown = job.shown[slot] == index;
      if (channel.slot != slot || !state.usable || (!shown && channel.compression != kCompressionRle)) {
        continue;
      }
      scratch.resize(channel.row_bytes);
      const auto columns = static_cast<std::size_t>(channel.width);
      const auto out_row_bytes = format.native_depth ? channel.row_bytes : columns;
      const bool direct = shown && sample_bytes == 1U;
      for (auto y = static_cast<std::size_t>(begin); y < static_cast<std::size_t>(end); ++y) {
        auto* out_row = shown ? out + y * out_row_bytes : nullptr;
        const auto* samples = row_samples(channel, state, y, direct ? out_row : scratch.data(), damaged);
        if (!shown || columns == 0U || samples == out_row) {
          continue;
        }
        if (format.native_depth) {
          store_native_samples(samples, columns, sample_bytes, out_row, sample_bytes);
        } else {
          channel_samples_to_8bit({samples, channel.row_bytes}, format.depth, channel.color, out_row);
        }
      }
    }
    job.damaged_rows += damaged;
  }

  struct PixelRowScratch {
    std::array<std::vector<std::uint8_t>, kPixelSlots + 1U> samples;
    std::array<std::vector<std::uint8_t>, kPixelSlots> converted;
    std::vector<std::uint8_t> zeros;
    CmykRowScratch cmyk;
    std::vector<std::uint16_t> source16;
    std::vector<std::uint16_t> rgb16;
  };
  using PixelRows = std::array<const std::uint8_t*, kPixelSlots>;

  void decode_pixel_rows(std::size_t layer, std::int32_t begin, std::int32_t end) {
    const auto& plan = plans[layer];
    auto& job = jobs[layer];
    const auto columns = static_cast<std::size_t>(plan.width);
    const auto row_bytes = columns * sample_bytes;
    PixelRowScratch scratch;
    for (auto& row : scratch.samples) {
      row.resize(row_bytes);
    }
    std::size_t damaged = 0;
    for (auto y = static_cast<std::size_t>(begin); y < static_cast<std::size_t>(end); ++y) {
      PixelRows rows{};
      for (std::size_t index = 0; index < plan.channels.size(); ++index) {
        const auto& channel = plan.channels[index];
        if (channel.slot == kSlotUserMask || channel.slot == kSlotRealUserMask || !job.channels[index].usable) {
          continue;
        }
        const bool shown = channel.slot != kSlotNone && job.shown[channel.slot] == index;
        if (!shown) {
          if (channel.compression == kCompressionRle) {
            (void)row_samples(channel, job.channels[index], y, scratch.samples[kPixelSlots].data(), damaged);
          }
          continue;
        }
        auto* kept = channel.slot < kColorSlots && job.source_planes[channel.slot] != nullptr
                         ? job.source_planes[channel.slot] + y * row_bytes
                         : nullptr;
        const auto* samples = row_samples(channel, job.channels[index], y,
                                          kept != nullptr ? kept : scratch.samples[channel.slot].data(), damaged);
        if (kept != nullptr && samples != kept && row_bytes != 0U) {
          std::memcpy(kept, samples, row_bytes);
        }
        rows[channel.slot] = samples;
      }
      if (columns == 0U) {
        continue;
      }
      if (job.native_pixels != nullptr) {
        write_native_row(plan, job, y, rows, scratch);
      }
      if (job.pixels != nullptr) {
        write_8bit_row(plan, job, y, rows, scratch);
      }
    }
    job.damaged_rows += damaged;
  }

  void write_8bit_row(const RecordPlan& plan, const LayerJob& job, std::size_t y, PixelRows rows,
                      PixelRowScratch& scratch) const {
    const auto columns = static_cast<std::size_t>(plan.width);
    const std::size_t channels = layer_format(plan).channels;
    if (sample_bytes != 1U) {
      for (std::size_t slot = 0; slot < rows.size(); ++slot) {
        if (rows[slot] != nullptr) {
          scratch.converted[slot].resize(columns);
          channel_samples_to_8bit({rows[slot], columns * sample_bytes}, format.depth, slot < kColorSlots,
                                  scratch.converted[slot].data());
          rows[slot] = scratch.converted[slot].data();
        }
      }
    }
    auto* out = job.pixels + y * columns * channels;
    const auto or_zeros = [&](const std::uint8_t* row) {
      if (row != nullptr) {
        return row;
      }
      scratch.zeros.resize(columns);
      return static_cast<const std::uint8_t*>(scratch.zeros.data());
    };
    if (cmyk) {
      // Even without color channels: Photoshop's planes start at full ink.
      cmyk_row_to_rgb(or_zeros(rows[0]), or_zeros(rows[1]), or_zeros(rows[2]), or_zeros(rows[3]), columns,
                      format.colors->icc, out, channels, scratch.cmyk);
    } else if (gray) {
      if (rows[0] != nullptr) {
        for (std::size_t x = 0; x < columns; ++x) {
          std::memcpy(out + x * channels, gray_table.data() + static_cast<std::size_t>(rows[0][x]) * 3U, 3U);
        }
      }
    } else if (lab) {
      if (plan.has_color) {
        const auto* lightness = or_zeros(rows[0]);
        const auto* a = or_zeros(rows[1]);
        const auto* b = or_zeros(rows[2]);
        for (std::size_t x = 0; x < columns; ++x) {
          const auto rgb = srgb8_from_lab8(lightness[x], a[x], b[x]);
          std::memcpy(out + x * channels, rgb.data(), rgb.size());
        }
      }
    } else if (rows[0] != nullptr && rows[1] != nullptr && rows[2] != nullptr) {
      if (rows[kSlotAlpha] != nullptr) {
        write_rgba(out, rows[0], rows[1], rows[2], rows[kSlotAlpha], columns);
        return;
      }
      write_rgb(out, channels, rows[0], rows[1], rows[2], columns);
    } else {
      for (std::size_t component = 0; component < 3U; ++component) {
        if (rows[component] != nullptr) {
          write_component(out + component, channels, rows[component], columns);
        }
      }
    }
    if (rows[kSlotAlpha] != nullptr) {
      write_component(out + 3U, channels, rows[kSlotAlpha], columns);
    }
  }

  void write_native_row(const RecordPlan& plan, const LayerJob& job, std::size_t y, const PixelRows& rows,
                        PixelRowScratch& scratch) const {
    const auto columns = static_cast<std::size_t>(plan.width);
    const auto stride = static_cast<std::size_t>(layer_format(plan).channels) * sample_bytes;
    auto* out = job.native_pixels + y * columns * stride;
    if (convert_native) {
      const std::size_t components = cmyk ? 4U : gray ? 1U : 3U;
      scratch.source16.assign(columns * components, 0);
      scratch.rgb16.resize(columns * 3U);
      for (std::size_t component = 0; component < components; ++component) {
        if (const auto* in = rows[component]; in != nullptr) {
          for (std::size_t x = 0; x < columns; ++x) {
            scratch.source16[x * components + component] =
                static_cast<std::uint16_t>((static_cast<unsigned>(in[x * 2U]) << 8U) | in[x * 2U + 1U]);
          }
        }
      }
      color_samples_to_rgb16(scratch.source16.data(), columns, format.color_mode, *format.colors,
                             lab_transform.has_value() ? &*lab_transform : nullptr, scratch.rgb16.data());
      for (std::size_t x = 0; x < columns; ++x) {
        std::memcpy(out + x * stride, scratch.rgb16.data() + x * 3U, 3U * sizeof(std::uint16_t));
      }
    } else {
      for (std::size_t component = 0; component < 3U; ++component) {
        if (const auto* in = rows[gray ? 0U : component]; in != nullptr) {
          store_native_samples(in, columns, sample_bytes, out + component * sample_bytes, stride);
        }
      }
    }
    if (rows[kSlotAlpha] != nullptr) {
      store_native_samples(rows[kSlotAlpha], columns, sample_bytes, out + 3U * sample_bytes, stride);
    }
  }

  const LayerPlaneFormat format;
  const bool cmyk;
  const bool gray;
  const bool lab;
  const bool native_color;
  const bool convert_native;
  const bool keep_source;
  const std::size_t sample_bytes;
  std::array<std::uint8_t, 256U * 3U> gray_table{};
  std::optional<LabToRgbTransform> lab_transform;

  std::vector<RecordPlan> plans;
  std::exception_ptr plan_failure;
  std::vector<LayerJob> jobs;

  std::mutex mutex;
  std::condition_variable changed;
  std::deque<Task> tasks;
  std::size_t next_layer{0};
  std::size_t inflated_in_flight{0};
  bool stopping{false};
  std::vector<std::thread> threads;
};

LayerPlaneDecoder::LayerPlaneDecoder(BigEndianReader& reader, std::span<const LayerRecord> records,
                                     const LayerPlaneFormat& format)
    : impl_(std::make_unique<Impl>(format)) {
  impl_->plan(reader, records);
  impl_->launch();
}

LayerPlaneDecoder::~LayerPlaneDecoder() = default;

DecodedLayerPlanes LayerPlaneDecoder::take(std::size_t index) {
  return impl_->take(index);
}

}  // namespace patchy::psd
