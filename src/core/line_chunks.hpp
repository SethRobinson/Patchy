#pragma once

#include "core/worker_budget.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <future>
#include <vector>

namespace patchy {

// Runs body(begin, end) over [0, count) lines in contiguous chunks of at least
// kMinLines lines, across workers when the plane is large and on the caller
// otherwise. For passes where a line reads only its own input (or input no line
// of the pass writes), so the result is the sequential one whatever the split.
template <typename Body>
void for_each_line_chunk(int count, std::int64_t plane_pixels, Body&& body) {
  constexpr int kMinLines = 64;
  constexpr std::int64_t kMinParallelPixels = 256 * 1024;
  const int chunks =
      plane_pixels < kMinParallelPixels
          ? 1
          : std::clamp(std::min(max_blocking_fanout_workers(std::min(hardware_worker_threads(), 16)),
                                count / kMinLines),
                       1, 16);
  if (chunks < 2) {
    body(0, count);
    return;
  }
  const int per_chunk = (count + chunks - 1) / chunks;
  std::vector<std::future<void>> jobs;
  jobs.reserve(static_cast<std::size_t>(chunks));
  for (int begin = 0; begin < count; begin += per_chunk) {
    const int end = std::min(count, begin + per_chunk);
    jobs.push_back(std::async(std::launch::async, [&body, begin, end] { body(begin, end); }));
  }
  for (auto& job : jobs) {
    job.get();
  }
}

namespace line_chunks_detail {
inline thread_local int whole_plane_scopes = 0;
}  // namespace line_chunks_detail

// Alive on a thread while it computes a plane other threads wait for: a cached
// style mask covering a whole layer, which every compositor strip that needs it
// blocks on (docs/performance-psd-open.md "The first picture"). Only then do the
// mask passes below split their lines. A strip's own window is computed while the
// other strips are busy with theirs, so splitting that would only add threads.
class WholePlaneScope {
public:
  WholePlaneScope() noexcept { ++line_chunks_detail::whole_plane_scopes; }
  ~WholePlaneScope() { --line_chunks_detail::whole_plane_scopes; }
  WholePlaneScope(const WholePlaneScope&) = delete;
  WholePlaneScope& operator=(const WholePlaneScope&) = delete;

  [[nodiscard]] static bool active() noexcept {
#ifdef __EMSCRIPTEN__
    // The strips already hold the pre-spawned pool workers (docs/wasm.md).
    return false;
#else
    return line_chunks_detail::whole_plane_scopes > 0;
#endif
  }
};

// for_each_line_chunk for the passes of a mask: on the caller alone outside a
// WholePlaneScope.
template <typename Body>
void for_each_mask_line_chunk(int count, std::int64_t plane_pixels, Body&& body) {
  if (WholePlaneScope::active()) {
    for_each_line_chunk(count, plane_pixels, body);
  } else {
    body(0, count);
  }
}

// The same for a pass that treats every value of a mask on its own:
// body(index) runs once for each index in [0, size).
template <typename Body>
void for_each_mask_value(std::size_t size, Body&& body) {
  constexpr std::size_t kBlock = 4096;
  const auto blocks = static_cast<int>((size + kBlock - 1U) / kBlock);
  for_each_mask_line_chunk(blocks, static_cast<std::int64_t>(size), [&body, size](int begin, int end) {
    const auto last = std::min(size, static_cast<std::size_t>(end) * kBlock);
    for (auto index = static_cast<std::size_t>(begin) * kBlock; index < last; ++index) {
      body(index);
    }
  });
}

}  // namespace patchy
