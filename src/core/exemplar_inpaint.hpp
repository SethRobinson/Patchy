#pragma once

#include "core/layer.hpp"

#include <atomic>
#include <cstdint>
#include <functional>

namespace patchy {

// Classic exemplar-based inpainting (Criminisi, Perez, Toyama 2003; Microsoft
// US 6987520 expired 2023-03-30; Efros-Leung 1999 prior art): the hole is
// filled from its boundary inward in a fixed priority order (confidence times
// isophote strength, integer math, lexicographic tie-breaks), and every target
// patch takes the best source patch found by an EXHAUSTIVE scan of a bounded
// window of the same image at the working resolution (integer L1 distance
// over the already-known pixels plus a fixed per-pixel penalty on the source
// offset, first-in-scan-order tie-break). Variation N > 0 (`attempt`) is
// Efros-Leung's own epsilon selection: the same exhaustive scan finds the
// best distance, and the copy comes from ONE of the candidates within a fixed
// slack of it, chosen by a splitmix64 draw seeded from (attempt, target cell).
// The near-best set is recomputed per target from that fresh full scan and
// discarded; it never persists, seeds another target, or narrows a later
// search. Each target's search is independent of every other patch's chosen
// offset: there is no offset field, no propagation from neighbouring patches,
// no perturbation of an offset, no stored or pruned candidate lists, no belief
// propagation, no coarse-to-fine map, and no patch rotation, scale, mirror, or
// color adaptation. Those are the claimed elements of Adobe's active
// US 8285055 / US 8340463 / US 8355592 (into 2031) and US 9396530 (to 2034),
// which this implementation deliberately does not practice. The user-facing
// fill (core/multiscale_inpaint.hpp) starts its smallest level with this one. Read
// docs/legal-constraints-filters.md ("Content-aware fill and exemplar inpainting")
// and docs/patent-research-inpainting.md before changing the search, the
// variation pick, or the fill order. Deterministic across toolchains: integers
// only, fixed scan orders, SIMD and scalar distance paths that produce the
// same sums, a parallel candidate scan whose reduction picks the smallest
// distance and then the smallest scan index, and a variation pick that counts
// the near-best candidates in scan order (strip counts sum in row order, so
// the k-th candidate is the same however the rows are split).
struct ExemplarInpaintOptions {
  std::int32_t patch_size{9};      // odd; the target and source patch side
  std::int32_t search_radius{96};  // half-size of the candidate window around a target
  // Added to a candidate's distance per pixel of Manhattan offset between the
  // source and target centres: a fixed geometric preference for nearby
  // sources that keeps a texture's phase continuous across a large hole.
  std::int32_t offset_penalty{2};
  // 0: every target copies the best candidate (byte-stable output). N > 0:
  // variation N, a deterministic near-best pick per target (see above); each
  // N is reproducible run to run and different N usually give different fills.
  std::int32_t attempt{0};
  // Among the candidates that match about as well as the best one (2 levels per known
  // pixel), copy the one whose new pixels best carry on the known ones along the rows or
  // the columns, so a stray object near the hole is not copied where plain surroundings
  // fit just as well. A looser limit cuts real detail (a hazy tree line lost a piece at 4).
  // Variations then draw only among candidates about that plain.
  // The match itself also counts how far a candidate's new pixels stray from a smooth blend
  // of the colors around the hole (the estimate that guides the search in Drori, Cohen-Or
  // and Yeshurun, "Fragment-Based Image Completion", SIGGRAPH 2003), past 48 levels: an
  // object the hole's edge cuts into then stops growing across it, while ordinary texture
  // and joints cost nothing. A lower limit smears a beach or a horizon into the blend.
  bool avoid_strays{false};
  bool single_threaded{false};     // skip the candidate-scan fan-out (PATCHY_RENDER_SINGLE_THREADED)
  // Polled once per copied patch; a set flag stops the fill (the image is
  // left unchanged and the result reports `cancelled`). Lets a host run the
  // fill on a worker thread and drop it when the settings change.
  const std::atomic<bool>* cancel{nullptr};
  // Optional cells that may not be sampled (row-major 8-bit over `excluded_bounds`,
  // non-zero = excluded): a source patch touching one is not a candidate, exactly like
  // one touching the hole. The pixels stay known for the target distances. Content-Aware
  // Move passes the drop region so the old spot never fills from where the object goes.
  const std::uint8_t* excluded{nullptr};
  Rect excluded_bounds{};
};

struct ExemplarInpaintResult {
  bool filled{false};        // false when some target patch had no usable source, or when cancelled
  bool cancelled{false};     // the cancel flag was seen
  std::int64_t patches{0};   // patches copied
};

// `image` is interleaved RGBA8, row-major, `width * 4` bytes per row, and is
// filled in place. `hole` is row-major 8-bit coverage over `bounds` (already
// clipped to the image): non-zero cells are filled. `progress(done, total)`
// runs once per copied patch with the pixel counts. Pixels outside the hole
// are never modified; when the result is not `filled`, the image is left
// unchanged.
[[nodiscard]] ExemplarInpaintResult exemplar_inpaint(
    std::uint8_t* image, std::int32_t width, std::int32_t height, const std::uint8_t* hole, Rect bounds,
    const ExemplarInpaintOptions& options, const std::function<void(std::int64_t, std::int64_t)>& progress = {});

// Tone match after the fill: the filled hole's low-pass band (a box blur of
// radius `blur_radius` over the HOLE cells of the fill only, normalized by
// their count) is replaced by the harmonic interpolation, across the hole, of
// that same low-pass read at the ring just outside it, leaving the fill's
// high-pass detail untouched. This is classic frequency separation plus the
// healing membrane of the expired US 6587592 (Dirichlet interpolation of
// boundary values, core/heal_membrane.hpp): no gradients are composited and
// no guidance field exists (US 9058699 stays untouched). It removes the
// brightness steps where fill fronts from differently lit edges meet. Nothing
// outside the hole is read, so content past the hole's edge cannot pull the
// fill toward itself (the issue #23 lift; see the implementation comment).
// `strength_percent` scales the per-pixel correction (100 = the full
// replacement, 0 = no change). `filled` is an RGBA8 image; only hole cells
// change.
void exemplar_match_tone(std::uint8_t* filled, std::int32_t width, std::int32_t height, const std::uint8_t* hole,
                         Rect bounds, std::int32_t blur_radius, std::int32_t strength_percent = 100);

// Content-Aware Move's fill of the spot an object leaves: ONE exemplar search for the
// whole hole. The hole plus a `ring`-cell band around it is a single target patch; every
// translation within `search_radius` is scored by an exhaustive scan in a fixed order
// (integer L1 over the band's known pixels on a fixed sample grid, plus a fixed penalty
// on the offset; the first smallest wins). Admissible offsets keep the shifted block on
// the image and off the hole, and the shifted hole off `excluded` (optional, 8-bit over
// `excluded_bounds`). The caller copies the hole from that offset and heals it with the
// membrane (the Patch tool's Source heal with the offset found here instead of dragged).
// Same legal form as exemplar_inpaint: exhaustive and independent, no offset field,
// propagation, perturbation, stored candidates or coarse map (docs/legal-constraints-filters.md).
struct ExemplarBlockMatch {
  bool found{false};
  std::int32_t dx{0};
  std::int32_t dy{0};
  std::int64_t distance{0};
  std::int64_t samples{0};     // band samples compared
  std::int64_t difference{0};  // their summed L1 (RGB) at the winner, without the offset penalty
  std::int64_t texture{0};     // summed L1 (RGB) from each sample to its right and lower neighbours
};
[[nodiscard]] ExemplarBlockMatch exemplar_block_match(const std::uint8_t* image, std::int32_t width,
                                                      std::int32_t height, const std::uint8_t* hole, Rect bounds,
                                                      std::int32_t ring, std::int32_t search_radius,
                                                      const std::uint8_t* excluded = nullptr,
                                                      Rect excluded_bounds = {});

}  // namespace patchy
