#pragma once

#include "core/exemplar_inpaint.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>

namespace patchy {

// The content-aware fill behind Remove Object, Edit > Fill, the Patch tool's Enter and
// Content-Aware Move: a copy fill worked out from a small version of the picture up to
// full size. Every filled pixel is an exact copy of a pixel outside the hole, plus one
// smooth tone offset that makes the hole's rim meet its surroundings.
//
// The picture around the hole is halved until the hole is shallow, and the smallest
// version is filled with exemplar_inpaint, guided by a smooth blend of the colors around
// the hole (avoid_strays). Then, from the smallest to full size:
//   1. Anchors: one hole cell per block of a regular lattice takes the best source found
//      by an EXHAUSTIVE scan of every valid place in the whole working window (integer L1
//      over the patch, plus a fixed penalty on the offset, first in scan order wins a
//      tie). In a long thin hole the scan covers a square around the cell instead.
//   2. Coherent copying (Ashikhmin, "Synthesizing Natural Textures", I3D 2001): each cell
//      takes the best of the places that continue its neighbours' sources.
//   3. Repeat passes redo the cells with their whole neighbourhood in place (Ashikhmin
//      2001; Harrison, "A Non-Hierarchical Procedure for Re-Synthesis of Complex
//      Textures", WSCG 2001).
// A finer level sees the coarser result only as COLOURS (the doubled picture is one more
// thing a patch is compared with). At the end the healing membrane of the expired
// US 6587592 (core/heal_membrane.hpp) carries the tone step at the rim smoothly inward.
//
// What must stay out, because other parties' active patents claim it (US 8285055 and its
// continuation US 8811749, US 8571328 and US 8861869, US 8340463, US 8233739 into 2031;
// US 9396530 into 2034): no source place is ever perturbed or drawn at random, here or
// next to a neighbour's; no list of several best places outlives one cell; no source
// place, offset or index passes between levels; no averaging of overlapping patches, no
// patch rotation, scale or mirror, no gradient-domain blending. Read
// docs/legal-constraints-filters.md ("Content-aware fill and exemplar inpainting") and
// docs/patent-research-inpainting-multiscale.md before changing any of the steps.
//
// Deterministic across toolchains: integers only, fixed scan and sweep orders, and
// anchors that do not depend on each other, so the thread count never changes the result.
struct MultiscaleInpaintOptions {
  // 0: the default fill. N > 0: variation N, exemplar_inpaint's near-best pick on the
  // smallest version plus a shifted anchor lattice. Reproducible run to run; variations
  // of a plain or strongly structured picture may coincide.
  std::int32_t attempt{0};
  bool single_threaded{false};
  // Polled at least once per anchor and every few hundred copied cells; a set flag stops
  // the fill (the image is left unchanged and the result reports `cancelled`).
  const std::atomic<bool>* cancel{nullptr};
  // As in ExemplarInpaintOptions: cells no source patch may touch.
  const std::uint8_t* excluded{nullptr};
  Rect excluded_bounds{};
};

// Threads for the full searches on a machine with `threads` of them: all of them up to 16,
// and past that all but four, which stay free for the interface and other programs. The
// web build stays at 16, the most its worker pool is sized for (docs/wasm-files-threads.md).
[[nodiscard]] constexpr int multiscale_inpaint_workers(int threads) noexcept {
#if defined(__EMSCRIPTEN__)
  return std::clamp(threads, 1, 16);
#else
  return std::max(std::clamp(threads, 1, 16), threads - 4);
#endif
}

// Same image, hole and result contract as exemplar_inpaint: `image` is RGBA8 filled in
// place, `hole` covers `bounds` (clipped to the image), nothing outside the hole changes,
// and an unfilled or cancelled result leaves the image alone. `patches` counts the full
// searches. `progress(done, total)` runs on the calling thread.
[[nodiscard]] ExemplarInpaintResult multiscale_inpaint(
    std::uint8_t* image, std::int32_t width, std::int32_t height, const std::uint8_t* hole, Rect bounds,
    const MultiscaleInpaintOptions& options, const std::function<void(std::int64_t, std::int64_t)>& progress = {});

}  // namespace patchy
