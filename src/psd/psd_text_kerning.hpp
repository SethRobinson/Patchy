#pragma once

// Manual kerning between Photoshop's records and Patchy's runs (docs/txt2-kept-settings.md,
// "Kerning"). Patchy says it on the letter in front of the gap: a run that is manual sets the gap
// after each of its letters. Photoshop says it in three places that disagree by a letter:
//   - the 'Txt2' object's /8, its kern runs: the number of the gap after a letter;
//   - the 'Txt2' style run's /11 (0 manual) and
//   - the TySh run's /AutoKerning false /Kerning <n>: both about the gap BEFORE a letter.
// So Photoshop draws the gap in front of a letter that is manual, or has a number, without the
// font's own pair kerning, also when nothing was set there (Photoshop 2027 captures).

#include "psd/psd_text_engine_block.hpp"
#include "psd/psd_text_runs.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace patchy::psd {

// What the records of one type layer say about kerning. `tysh` has one entry per TySh style run,
// the text's closing paragraph mark included.
struct TextKerningRecords {
  std::span<const TextStyleRunKerning> tysh;
  // The layer's 'Txt2' object, when it has one.
  std::span<const TextStyleRunKerning> object_styles;
  std::span<const TextKernNumber> object_numbers;
  // Patchy wrote these records and nothing changed them since: its TySh then names every manual
  // gap, so a gap Photoshop would draw without pair kerning keeps the font's.
  bool patchy_signed{false};
};

// The kerning of the gap after each letter of `text`, as entries that cover it; empty when the
// records say nothing.
[[nodiscard]] std::vector<TextStyleRunKerning> text_gap_kerning(std::span<const std::uint16_t> text,
                                                                const TextKerningRecords& records);

// The runs as the TySh states kerning: each letter's run says what the gap before it takes.
// Runs without manual kerning come back as they are.
[[nodiscard]] std::vector<PsdTextStyleRun> runs_with_tysh_kerning(std::span<const PsdTextStyleRun> runs,
                                                                  std::span<const std::uint16_t> text);

// The runs and kern numbers the 'Txt2' object states. `numbers` is empty, and the runs come back
// as they are, when no run has manual kerning.
struct TextObjectKerning {
  std::vector<PsdTextStyleRun> runs;
  std::vector<TextKernNumber> numbers;
};
[[nodiscard]] TextObjectKerning text_object_kerning(std::span<const PsdTextStyleRun> runs,
                                                    std::span<const std::uint16_t> text);

}  // namespace patchy::psd
