#include "core/exemplar_inpaint.hpp"
#include "core/multiscale_inpaint.hpp"
#include "core/splitmix64.hpp"
#include "remove_object_fixture.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

struct Picture {
  std::int32_t width{0};
  std::int32_t height{0};
  std::vector<std::uint8_t> pixels;  // RGBA8

  Picture(std::int32_t w, std::int32_t h)
      : width(w), height(h), pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 255U) {}
  [[nodiscard]] std::uint8_t* at(std::int32_t x, std::int32_t y) {
    return pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4U;
  }
  void set(std::int32_t x, std::int32_t y, std::int32_t r, std::int32_t g, std::int32_t b) {
    auto* p = at(x, y);
    p[0] = static_cast<std::uint8_t>(std::clamp(r, 0, 255));
    p[1] = static_cast<std::uint8_t>(std::clamp(g, 0, 255));
    p[2] = static_cast<std::uint8_t>(std::clamp(b, 0, 255));
  }
};

bool inside(const patchy::Rect& r, std::int32_t x, std::int32_t y) {
  return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

std::vector<std::uint8_t> full_hole(const patchy::Rect& bounds) {
  return std::vector<std::uint8_t>(static_cast<std::size_t>(bounds.width) * static_cast<std::size_t>(bounds.height),
                                   255U);
}

// The object to remove: a flat red block over the hole.
void cover(Picture& picture, const patchy::Rect& bounds) {
  for (std::int32_t y = bounds.y; y < bounds.y + bounds.height; ++y) {
    for (std::int32_t x = bounds.x; x < bounds.x + bounds.width; ++x) {
      picture.set(x, y, 255, 0, 0);
    }
  }
}

patchy::ExemplarInpaintResult fill(Picture& picture, const patchy::Rect& bounds,
                                   const patchy::MultiscaleInpaintOptions& options = {}) {
  const auto hole = full_hole(bounds);
  return patchy::multiscale_inpaint(picture.pixels.data(), picture.width, picture.height, hole.data(), bounds, options);
}

std::int64_t changed_outside(const Picture& a, const Picture& b, const patchy::Rect& bounds) {
  std::int64_t count = 0;
  for (std::int32_t y = 0; y < a.height; ++y) {
    for (std::int32_t x = 0; x < a.width; ++x) {
      const auto offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(a.width) + static_cast<std::size_t>(x)) * 4U;
      if (!inside(bounds, x, y) && std::memcmp(a.pixels.data() + offset, b.pixels.data() + offset, 4U) != 0) {
        ++count;
      }
    }
  }
  return count;
}

// FNV-1a over the pixels, for results pinned across toolchains.
std::uint64_t picture_hash(const Picture& picture) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const auto byte : picture.pixels) {
    hash = (hash ^ byte) * 1099511628211ULL;
  }
  return hash;
}

// Pixels whose largest channel difference passes `slack`.
std::int64_t different_pixels(const Picture& a, const Picture& b, std::int32_t slack) {
  std::int64_t count = 0;
  for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
    std::int32_t largest = 0;
    for (std::size_t c = 0; c < 4U; ++c) {
      largest = std::max(largest, std::abs(static_cast<std::int32_t>(a.pixels[i + c]) - b.pixels[i + c]));
    }
    count += largest > slack ? 1 : 0;
  }
  return count;
}

// Rough stone: three scales of splitmix64 noise.
Picture stone(std::int32_t width, std::int32_t height) {
  Picture picture(width, height);
  const auto noise = [](std::int32_t x, std::int32_t y, std::uint64_t salt, std::int32_t amplitude) {
    const auto draw = patchy::splitmix64((static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 32U) ^
                                         static_cast<std::uint32_t>(x) ^ (salt << 56U));
    return static_cast<std::int32_t>((draw >> 33U) % static_cast<std::uint64_t>(2 * amplitude + 1)) - amplitude;
  };
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const auto level = 128 + noise(x, y, 1, 10) + noise(x / 4, y / 4, 2, 24) + noise(x / 13, y / 11, 3, 30);
      picture.set(x, y, level + 12, level, level - 14);
    }
  }
  return picture;
}

// Two beams cross under the object, and the only other crossing lies 170 px to the right:
// past the 96 px the single-scale fill searches. The crossing comes back.
void multiscale_inpaint_finds_texture_far_from_the_hole() {
  Picture original(520, 300);
  for (std::int32_t y = 0; y < original.height; ++y) {
    for (std::int32_t x = 0; x < original.width; ++x) {
      const bool upright = (x >= 152 && x < 168) || (x >= 322 && x < 338);
      const bool level = y >= 142 && y < 158;
      if (upright && level) {
        original.set(x, y, 40, 200, 60);  // the joint both beams share
      } else if (upright) {
        original.set(x, y, 90, 60, 40);
      } else if (level) {
        original.set(x, y, 60, 60, 110);
      } else {
        original.set(x, y, 205, 205, 200);
      }
    }
  }
  const patchy::Rect bounds{130, 120, 60, 60};
  auto damaged = original;
  cover(damaged, bounds);
  auto filled = damaged;
  const auto result = fill(filled, bounds);
  CHECK(result.filled && !result.cancelled);
  CHECK(result.patches > 0);
  CHECK(changed_outside(filled, original, bounds) == 0);
  const auto wrong = different_pixels(filled, original, 12);
  std::cout << "multiscale crossing: " << wrong << " of 3600 pixels differ\n";
  CHECK(wrong <= 180);
  const auto* joint = filled.at(160, 150);
  CHECK(joint[1] > 180 && joint[0] < 60);

  // The single-scale fill cannot see that joint.
  auto near = damaged;
  const auto hole = full_hole(bounds);
  patchy::ExemplarInpaintOptions near_options;
  near_options.search_radius = 96;
  CHECK(patchy::exemplar_inpaint(near.pixels.data(), near.width, near.height, hole.data(), bounds, near_options).filled);
  CHECK(near.at(160, 150)[1] < 180);
}

// Same bytes on every run, on one thread and on every toolchain (the pinned hash), other
// bytes for each variation, and nothing outside the hole changes. A hole this deep runs
// more than one scale.
void multiscale_inpaint_is_deterministic_and_varies_by_attempt() {
  const auto original = stone(150, 130);
  const patchy::Rect bounds{55, 45, 40, 38};
  auto damaged = original;
  cover(damaged, bounds);
  const auto run = [&](std::int32_t attempt, bool single_threaded) {
    auto picture = damaged;
    patchy::MultiscaleInpaintOptions options;
    options.attempt = attempt;
    options.single_threaded = single_threaded;
    CHECK(fill(picture, bounds, options).filled);
    return picture;
  };
  const auto first = run(0, false);
  CHECK(run(0, false).pixels == first.pixels);
  CHECK(run(0, true).pixels == first.pixels);
  CHECK(changed_outside(first, original, bounds) == 0);
  const auto one = run(1, false);
  const auto two = run(2, false);
  CHECK(run(1, true).pixels == one.pixels);
  CHECK(one.pixels != first.pixels && two.pixels != first.pixels && one.pixels != two.pixels);
  CHECK(changed_outside(one, original, bounds) == 0);
  // No trace of the red block, and stone colors throughout.
  for (std::int32_t y = bounds.y; y < bounds.y + bounds.height; ++y) {
    for (std::int32_t x = bounds.x; x < bounds.x + bounds.width; ++x) {
      const auto* p = first.pixels.data() + (static_cast<std::size_t>(y) * 150U + static_cast<std::size_t>(x)) * 4U;
      CHECK(p[0] >= p[1] && p[0] - p[1] < 60 && p[3] == 255);
    }
  }
  const auto hash = picture_hash(first);
  std::cout << "multiscale stone hash " << hash << "\n";
  CHECK(hash == 17877418098838108096ULL);
}

// Never fewer threads than the 16 (or all, on a smaller machine) the fill started out with;
// past 20 all but four.
void multiscale_inpaint_leaves_four_threads_free_on_large_machines() {
  CHECK(patchy::multiscale_inpaint_workers(0) == 1);
  CHECK(patchy::multiscale_inpaint_workers(1) == 1);
  CHECK(patchy::multiscale_inpaint_workers(4) == 4);
  CHECK(patchy::multiscale_inpaint_workers(12) == 12);
  CHECK(patchy::multiscale_inpaint_workers(16) == 16);
  CHECK(patchy::multiscale_inpaint_workers(20) == 16);
#if !defined(__EMSCRIPTEN__)
  CHECK(patchy::multiscale_inpaint_workers(24) == 20);
  CHECK(patchy::multiscale_inpaint_workers(32) == 28);
#else
  CHECK(patchy::multiscale_inpaint_workers(32) == 16);
#endif
}

// Issue #23's banner: the band stays dark, its stripe stays, no white is dragged in from
// the dots beside it, with and without the tone match.
void multiscale_inpaint_keeps_the_banner_dark() {
  const auto f = patchy::test::make_banner_fixture();
  const patchy::Rect bounds{f.hole_x, f.hole_y, f.hole_width, f.hole_height};
  const auto hole = f.hole_mask();
  for (const auto attempt : {0, 1, 2, 3, 4, 5}) {
    for (const auto strength : {0, 100}) {
      auto image = f.pixels;
      patchy::MultiscaleInpaintOptions options;
      options.attempt = attempt;
      CHECK(patchy::multiscale_inpaint(image.data(), f.width, f.height, hole.data(), bounds, options).filled);
      patchy::exemplar_match_tone(image.data(), f.width, f.height, hole.data(), bounds, 24, strength);
      double band_sum = 0.0;
      double stripe_sum = 0.0;
      std::int32_t band_count = 0;
      std::int32_t stripe_count = 0;
      std::int32_t bright = 0;
      for (std::int32_t y = f.hole_y; y < f.hole_y + f.hole_height; ++y) {
        for (std::int32_t x = f.hole_x; x < f.hole_x + f.hole_width; ++x) {
          const auto* p = image.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(f.width) +
                                          static_cast<std::size_t>(x)) * 4U;
          const auto luminance = (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8;
          bright += luminance > 160 ? 1 : 0;
          (f.in_stripe(y) ? stripe_sum : band_sum) += luminance;
          ++(f.in_stripe(y) ? stripe_count : band_count);
        }
      }
      const auto band = band_sum / band_count;
      const auto stripe = stripe_sum / stripe_count;
      std::cout << "multiscale banner attempt=" << attempt << " tone=" << strength << " band=" << band
                << " stripe=" << stripe << " bright=" << bright << "\n";
      CHECK(std::abs(band - f.band_value) <= 12.0);
      CHECK(stripe - band >= 0.5 * (f.stripe_value - f.band_value));
      CHECK(bright <= 12);
    }
  }
}

// Progress rises to the end; a flag raised during the fill stops it and leaves the image
// alone, and a flag raised before it does nothing at all.
void multiscale_inpaint_reports_progress_and_cancels() {
  const patchy::Rect bounds{120, 90, 110, 90};
  auto damaged = stone(360, 280);
  cover(damaged, bounds);
  const auto hole = full_hole(bounds);
  std::atomic<bool> cancel{false};
  patchy::MultiscaleInpaintOptions options;
  options.cancel = &cancel;
  std::int64_t last_permille = -1;
  std::int64_t calls = 0;
  auto complete = damaged;
  CHECK(patchy::multiscale_inpaint(complete.pixels.data(), complete.width, complete.height, hole.data(), bounds,
                                   options, [&](std::int64_t done, std::int64_t total) {
                                     CHECK(total > 0 && done >= 0 && done <= total);
                                     const auto permille = done * 1000 / total;
                                     CHECK(permille >= last_permille);
                                     last_permille = permille;
                                     ++calls;
                                   }).filled);
  CHECK(last_permille == 1000 && calls > 10);
  auto stopped = damaged;
  std::int64_t seen = 0;
  const auto result = patchy::multiscale_inpaint(stopped.pixels.data(), stopped.width, stopped.height, hole.data(),
                                                 bounds, options, [&](std::int64_t, std::int64_t) {
                                                   if (++seen == 5) {
                                                     cancel.store(true);
                                                   }
                                                 });
  CHECK(result.cancelled && !result.filled);
  CHECK(stopped.pixels == damaged.pixels);
  CHECK(seen < calls);
  const auto refused = patchy::multiscale_inpaint(stopped.pixels.data(), stopped.width, stopped.height, hole.data(),
                                                  bounds, options);
  CHECK(refused.cancelled && !refused.filled);
  CHECK(stopped.pixels == damaged.pixels);
}

// Excluded cells never lend a pixel or a tone; a hole that leaves no clean patch refuses
// and changes nothing; a hole far deeper than any patch still fills; transparent
// surroundings stay transparent.
void multiscale_inpaint_respects_excluded_and_missing_sources() {
  Picture halves(200, 140);
  for (std::int32_t y = 0; y < halves.height; ++y) {
    for (std::int32_t x = 0; x < halves.width; ++x) {
      halves.set(x, y, x >= 110 ? 0 : 120, x >= 110 ? 0 : 120, x >= 110 ? 255 : 120);
    }
  }
  const patchy::Rect bounds{70, 45, 40, 50};
  cover(halves, bounds);
  const auto hole = full_hole(bounds);
  const std::vector<std::uint8_t> excluded(static_cast<std::size_t>(90) * 140U, 255U);
  patchy::MultiscaleInpaintOptions options;
  options.excluded = excluded.data();
  options.excluded_bounds = patchy::Rect{110, 0, 90, 140};
  auto filled = halves;
  CHECK(patchy::multiscale_inpaint(filled.pixels.data(), filled.width, filled.height, hole.data(), bounds, options)
            .filled);
  for (std::int32_t y = bounds.y; y < bounds.y + bounds.height; ++y) {
    for (std::int32_t x = bounds.x; x < bounds.x + bounds.width; ++x) {
      const auto* p = filled.at(x, y);
      CHECK(p[0] == 120 && p[1] == 120 && p[2] == 120);
    }
  }

  // The blue half beside the hole is another object, not a change of light: with nothing
  // excluded its edge may be continued, but the gray keeps its tone.
  auto open = halves;
  CHECK(fill(open, bounds).filled);
  for (std::int32_t y = bounds.y; y < bounds.y + bounds.height; ++y) {
    const auto* p = open.at(bounds.x + 4, y);
    CHECK(p[0] == 120 && p[1] == 120 && p[2] == 120);
  }

  auto crowded = stone(96, 64);
  const auto before = crowded.pixels;
  const auto refused = fill(crowded, patchy::Rect{4, 4, 88, 56});
  CHECK(!refused.filled && !refused.cancelled);
  CHECK(crowded.pixels == before);

  Picture plain(420, 320);
  for (std::int32_t y = 0; y < plain.height; ++y) {
    for (std::int32_t x = 0; x < plain.width; ++x) {
      plain.set(x, y, 90, 120, 150);
    }
  }
  const patchy::Rect deep{50, 50, 320, 220};
  auto covered = plain;
  cover(covered, deep);
  CHECK(fill(covered, deep).filled);
  CHECK(covered.pixels == plain.pixels);

  Picture clear(200, 160);
  std::fill(clear.pixels.begin(), clear.pixels.end(), std::uint8_t{0});
  const auto empty = clear.pixels;
  const patchy::Rect spot{70, 50, 60, 60};
  cover(clear, spot);
  CHECK(fill(clear, spot).filled);
  CHECK(clear.pixels == empty);
}

// A wire across a block wall: a hole far longer than it is thick. Every stretch of it has to
// find its own source, or a joint lands in the middle of a block. The wire is thinner than
// the search lattice is wide here, and one of the rows falls between its lines.
void multiscale_inpaint_follows_a_thin_hole() {
  constexpr std::int32_t joint_width = 10;
  const std::vector<std::int32_t> joints{61, 187, 270, 402, 489, 640, 733, 861};
  const auto joint = [&](std::int32_t x) {
    return std::any_of(joints.begin(), joints.end(), [&](std::int32_t at) { return x >= at && x < at + joint_width; });
  };
  auto original = stone(940, 420);
  for (std::int32_t y = 0; y < original.height; ++y) {
    for (std::int32_t x = 0; x < original.width; ++x) {
      if (joint(x)) {
        const auto grain = original.at(x, y)[1] / 8;
        original.set(x, y, 20 + grain, 16 + grain, 12 + grain);
      }
    }
  }
  for (const auto row : {196, 199}) {
    const patchy::Rect bounds{6, row, 928, 3};
    auto filled = original;
    cover(filled, bounds);
    CHECK(fill(filled, bounds).filled);
    std::int32_t misplaced = 0;
    for (std::int32_t x = bounds.x; x < bounds.x + bounds.width; ++x) {
      std::int32_t sum = 0;
      for (std::int32_t y = bounds.y; y < bounds.y + bounds.height; ++y) {
        sum += filled.at(x, y)[1];
      }
      const auto mean = sum / bounds.height;
      misplaced += joint(x) == (mean < 58) ? 0 : 1;
    }
    std::cout << "multiscale thin hole at row " << row << ": " << misplaced << " columns misplaced\n";
    CHECK(misplaced <= 8);
  }
}

// A lamp stood on a dark stool in front of a pale curtain, and the selection cuts into the
// stool: the stool must not grow up through the whole curtain. The posts beside it are what
// a growing stool would be copied from.
void multiscale_inpaint_does_not_grow_an_object_the_selection_touches() {
  auto original = stone(520, 360);
  constexpr std::int32_t stool_top = 250;
  for (std::int32_t y = 0; y < original.height; ++y) {
    for (std::int32_t x = 0; x < original.width; ++x) {
      const auto grain = (original.at(x, y)[1] - 128) / 8;
      const bool stool = y >= stool_top && x >= 180 && x < 220;
      const bool post = y >= 90 && ((x >= 60 && x < 100) || (x >= 380 && x < 420));
      if (stool || post) {
        original.set(x, y, 62 + grain, 40 + grain, 30 + grain);
      } else {
        const auto fold = (x / 9) % 2 == 0 ? 6 : 0;
        original.set(x, y, 232 + fold + grain, 228 + fold + grain, 216 + fold + grain);
      }
    }
  }
  for (const auto reach : {6, 14, 22}) {
    const patchy::Rect bounds{155, 60, 90, stool_top + reach - 60};
    auto filled = original;
    cover(filled, bounds);
    CHECK(fill(filled, bounds).filled);
    std::int32_t dark = 0;
    for (std::int32_t y = bounds.y; y < stool_top - 40; ++y) {
      for (std::int32_t x = bounds.x; x < bounds.x + bounds.width; ++x) {
        dark += filled.at(x, y)[1] < 140 ? 1 : 0;
      }
    }
    std::cout << "multiscale stool reaching " << reach << " px: " << dark << " dark pixels in the curtain\n";
    CHECK(dark == 0);
    // The smooth guide's part of the distance has its own SIMD paths; this result needs them.
    if (reach == 14) {
      const auto hash = picture_hash(filled);
      std::cout << "multiscale stool hash " << hash << "\n";
      CHECK(hash == 17451517997289684841ULL);
    }
  }
}

}  // namespace

std::vector<patchy::test::TestCase> multiscale_inpaint_tests() {
  return {
      {"multiscale_inpaint_does_not_grow_an_object_the_selection_touches",
       multiscale_inpaint_does_not_grow_an_object_the_selection_touches},
      {"multiscale_inpaint_finds_texture_far_from_the_hole", multiscale_inpaint_finds_texture_far_from_the_hole},
      {"multiscale_inpaint_follows_a_thin_hole", multiscale_inpaint_follows_a_thin_hole},
      {"multiscale_inpaint_is_deterministic_and_varies_by_attempt",
       multiscale_inpaint_is_deterministic_and_varies_by_attempt},
      {"multiscale_inpaint_keeps_the_banner_dark", multiscale_inpaint_keeps_the_banner_dark},
      {"multiscale_inpaint_leaves_four_threads_free_on_large_machines",
       multiscale_inpaint_leaves_four_threads_free_on_large_machines},
      {"multiscale_inpaint_reports_progress_and_cancels", multiscale_inpaint_reports_progress_and_cancels},
      {"multiscale_inpaint_respects_excluded_and_missing_sources",
       multiscale_inpaint_respects_excluded_and_missing_sources},
  };
}
