#pragma once

// A test hook of the transform resamplers (canvas_widget_transform.cpp), kept out of
// canvas_widget.hpp so it costs no rebuild of the canvas's users.

#include <cstdint>

namespace patchy::ui {

// resample_transformed_rgba8 and resample_transformed_gray8 copy the source for a move by
// whole pixels (see their "whole-pixel move" comments). Off, they sample every pixel as for
// any other transform: the reference the copy must match byte for byte
// (ui_transform_resample_whole_pixel_move_matches_sampling).
void set_transform_whole_pixel_move_copy_for_testing(bool enabled) noexcept;
// How many resamples took the copy so far, for tests that must know it ran.
[[nodiscard]] std::uint64_t transform_whole_pixel_move_copies_for_testing() noexcept;

}  // namespace patchy::ui
