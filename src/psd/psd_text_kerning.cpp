#include "psd/psd_text_kerning.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace patchy::psd {

namespace {

bool is_text_break(std::uint16_t unit) {
  return unit == '\r' || unit == '\n' || unit == 0x0003U || unit == 0x2028U || unit == 0x2029U;
}

// A unit that belongs to the letter before it: the second half of a surrogate pair, a combining
// mark, a joiner or a variation selector. No gap comes before it.
bool continues_letter(std::uint16_t unit) {
  return (unit >= 0xDC00U && unit <= 0xDFFFU) || (unit >= 0x0300U && unit <= 0x036FU) ||
         (unit >= 0x0591U && unit <= 0x05BDU) || (unit >= 0x064BU && unit <= 0x065FU) || unit == 0x0670U ||
         (unit >= 0x1AB0U && unit <= 0x1AFFU) || unit == 0x200DU || (unit >= 0x20D0U && unit <= 0x20FFU) ||
         (unit >= 0xFE00U && unit <= 0xFE0FU) || (unit >= 0xFE20U && unit <= 0xFE2FU);
}

struct Letter {
  std::size_t start{0};
  std::size_t end{0};
  bool is_break{false};
};

std::vector<Letter> letters_of(std::span<const std::uint16_t> text) {
  std::vector<Letter> letters;
  letters.reserve(text.size());
  for (std::size_t unit = 0; unit < text.size(); ++unit) {
    if (!letters.empty() && !letters.back().is_break && continues_letter(text[unit])) {
      letters.back().end = unit + 1U;
      continue;
    }
    letters.push_back(Letter{unit, unit + 1U, is_text_break(text[unit])});
  }
  return letters;
}

struct Kerning {
  std::optional<int> mode;
  double number{0.0};

  [[nodiscard]] bool manual() const { return mode.has_value() && *mode == kTextKerningManual; }
  friend bool operator==(const Kerning&, const Kerning&) = default;
};

// One value per unit from entries that say how many units each covers.
template <typename Entry>
std::vector<const Entry*> entries_per_unit(std::span<const Entry> entries, std::size_t units) {
  std::vector<const Entry*> result(units, nullptr);
  std::size_t unit = 0;
  for (const auto& entry : entries) {
    for (int i = 0; i < entry.length && unit < units; ++i) {
      result[unit++] = &entry;
    }
  }
  return result;
}

double finite_or_zero(double value) { return std::isfinite(value) ? value : 0.0; }

// The runs cut where `kerning_of` changes inside them, each piece with its kerning.
template <typename KerningOf>
std::vector<PsdTextStyleRun> runs_cut_by_kerning(std::span<const PsdTextStyleRun> runs, const KerningOf& kerning_of) {
  std::vector<PsdTextStyleRun> result;
  result.reserve(runs.size());
  for (const auto& run : runs) {
    if (run.length <= 0 || run.start < 0) {
      result.push_back(run);
      continue;
    }
    for (int unit = run.start; unit < run.start + run.length;) {
      const Kerning kerning = kerning_of(static_cast<std::size_t>(unit), run);
      int end = unit + 1;
      while (end < run.start + run.length && kerning_of(static_cast<std::size_t>(end), run) == kerning) {
        ++end;
      }
      auto piece = run;
      piece.start = unit;
      piece.length = end - unit;
      piece.kerning_mode = kerning.mode.value_or(kTextKerningMetrics);
      piece.kerning = piece.kerning_mode == kTextKerningManual ? kerning.number : 0.0;
      result.push_back(std::move(piece));
      unit = end;
    }
  }
  return result;
}

bool any_manual_kerning(std::span<const PsdTextStyleRun> runs) {
  return std::any_of(runs.begin(), runs.end(),
                     [](const PsdTextStyleRun& run) { return run.kerning_mode == kTextKerningManual; });
}

// Per unit, the run that covers it.
std::vector<const PsdTextStyleRun*> runs_per_unit(std::span<const PsdTextStyleRun> runs, std::size_t units) {
  std::vector<const PsdTextStyleRun*> result(units, nullptr);
  for (const auto& run : runs) {
    for (int unit = std::max(0, run.start); unit < run.start + run.length; ++unit) {
      if (static_cast<std::size_t>(unit) < units) {
        result[static_cast<std::size_t>(unit)] = &run;
      }
    }
  }
  return result;
}

// Per unit, the number of the gap after it, for the last unit of each letter whose run is manual.
std::vector<std::optional<double>> gap_numbers(std::span<const PsdTextStyleRun> runs,
                                               std::span<const std::uint16_t> text) {
  const auto covering = runs_per_unit(runs, text.size());
  std::vector<std::optional<double>> numbers(text.size());
  for (const auto& letter : letters_of(text)) {
    const auto* run = covering[letter.start];
    if (!letter.is_break && run != nullptr && run->kerning_mode == kTextKerningManual) {
      numbers[letter.end - 1U] = finite_or_zero(run->kerning);
    }
  }
  return numbers;
}

}  // namespace

std::vector<TextStyleRunKerning> text_gap_kerning(std::span<const std::uint16_t> text,
                                                  const TextKerningRecords& records) {
  const bool has_object = !records.object_styles.empty() || !records.object_numbers.empty();
  if (text.empty() || (!has_object && records.tysh.empty())) {
    return {};
  }
  const auto letters = letters_of(text);
  std::vector<Kerning> kerning(letters.size());

  // The gap after a letter is what the TySh says about the unit that follows it.
  const auto tysh = entries_per_unit(records.tysh, text.size() + 1U);
  const auto tysh_gap = [&](const Letter& letter) -> std::optional<double> {
    const auto* entry = tysh[letter.end];
    if (letter.is_break || entry == nullptr || entry->mode != kTextKerningManual) {
      return std::nullopt;
    }
    return finite_or_zero(entry->kerning.value_or(0.0));
  };

  if (!has_object) {
    for (std::size_t index = 0; index < letters.size(); ++index) {
      if (const auto number = tysh_gap(letters[index]); number.has_value()) {
        kerning[index] = Kerning{kTextKerningManual, *number};
      } else {
        kerning[index].mode = kTextKerningMetrics;
      }
    }
  } else {
    const auto styles = entries_per_unit(records.object_styles, text.size());
    const auto numbers = entries_per_unit(records.object_numbers, text.size());
    // A Patchy before the kern runs said it on the letter itself, in both records.
    const bool patchy_gaps = records.patchy_signed && !records.object_numbers.empty();
    std::vector<bool> has_number(letters.size(), false);
    for (std::size_t index = 0; index < letters.size(); ++index) {
      const auto& letter = letters[index];
      const auto* style = styles[letter.start];
      if (style != nullptr) {
        kerning[index].mode = style->mode;
        // The number beside the mode is an older Patchy's; in Photoshop's files that key turns letters.
        kerning[index].number = kerning[index].manual() && records.patchy_signed
                                    ? finite_or_zero(style->kerning.value_or(0.0))
                                    : 0.0;
      }
      if (patchy_gaps) {
        if (const auto number = tysh_gap(letter); number.has_value()) {
          kerning[index] = Kerning{kTextKerningManual, *number};
        } else if (kerning[index].manual()) {
          kerning[index] = Kerning{kTextKerningMetrics, 0.0};
        }
        continue;
      }
      if (letter.is_break) {
        continue;
      }
      for (auto unit = letter.end; unit-- > letter.start;) {
        if (numbers[unit] != nullptr && numbers[unit]->kerning.has_value()) {
          kerning[index] = Kerning{kTextKerningManual, finite_or_zero(*numbers[unit]->kerning)};
          has_number[index] = true;
          break;
        }
      }
    }
    if (!records.patchy_signed) {
      // Photoshop draws the gap before a manual letter without the font's kerning.
      const auto stated = kerning;
      for (std::size_t index = 0; index + 1U < letters.size(); ++index) {
        if (!letters[index].is_break && !letters[index + 1U].is_break && !has_number[index] &&
            stated[index + 1U].manual() && stated[index].mode != kTextKerningOptical) {
          kerning[index] = Kerning{kTextKerningManual, 0.0};
        }
      }
    }
  }
  // A break has no gap of its own: it follows its line, so one setting stays one run.
  for (std::size_t index = 0; index < letters.size(); ++index) {
    if (letters[index].is_break && index > 0U) {
      kerning[index] = kerning[index - 1U];
    }
  }

  std::vector<TextStyleRunKerning> result;
  for (std::size_t index = 0; index < letters.size(); ++index) {
    const auto length = static_cast<int>(letters[index].end - letters[index].start);
    if (index > 0U && kerning[index] == kerning[index - 1U]) {
      result.back().length += length;
      continue;
    }
    TextStyleRunKerning entry;
    entry.length = length;
    entry.mode = kerning[index].mode;
    if (kerning[index].manual()) {
      entry.kerning = kerning[index].number;
    }
    result.push_back(entry);
  }
  return result;
}

std::vector<PsdTextStyleRun> runs_with_tysh_kerning(std::span<const PsdTextStyleRun> runs,
                                                    std::span<const std::uint16_t> text) {
  if (!any_manual_kerning(runs)) {
    return {runs.begin(), runs.end()};
  }
  const auto numbers = gap_numbers(runs, text);
  // The closing paragraph mark says what follows the last letter.
  std::vector<PsdTextStyleRun> covering(runs.begin(), runs.end());
  if (auto& last = covering.back(); last.length > 0) {
    last.length = std::max(last.length, static_cast<int>(text.size()) - last.start);
  }
  return runs_cut_by_kerning(std::span<const PsdTextStyleRun>(covering), [&numbers](std::size_t unit, const PsdTextStyleRun& run) {
    Kerning kerning;
    kerning.mode = run.kerning_mode == kTextKerningOptical ? kTextKerningOptical : kTextKerningMetrics;
    if (unit > 0U && unit - 1U < numbers.size() && numbers[unit - 1U].has_value()) {
      kerning = Kerning{kTextKerningManual, *numbers[unit - 1U]};
    }
    return kerning;
  });
}

TextObjectKerning text_object_kerning(std::span<const PsdTextStyleRun> runs, std::span<const std::uint16_t> text) {
  TextObjectKerning result;
  if (!any_manual_kerning(runs)) {
    result.runs.assign(runs.begin(), runs.end());
    return result;
  }
  auto numbers = gap_numbers(runs, text);
  // A gap of 0 right before another manual letter, and after one that is not, stays unsaid: the
  // letter after it already tells Photoshop, while a number here would take the font's kerning
  // from the gap before this letter as well (one more gap on every reopen and save).
  std::vector<bool> unsaid(text.size(), false);
  const auto letters = letters_of(text);
  const auto manual = [&](std::size_t index) {
    return !letters[index].is_break && numbers[letters[index].end - 1U].has_value();
  };
  for (std::size_t index = letters.size(); index-- > 1U;) {
    if (manual(index) && *numbers[letters[index].end - 1U] == 0.0 && index + 1U < letters.size() &&
        manual(index + 1U) && !manual(index - 1U) && !letters[index - 1U].is_break) {
      for (auto unit = letters[index].start; unit < letters[index].end; ++unit) {
        unsaid[unit] = true;
      }
    }
  }
  result.runs = runs_cut_by_kerning(runs, [&unsaid](std::size_t unit, const PsdTextStyleRun& run) {
    if (unit < unsaid.size() && unsaid[unit]) {
      return Kerning{kTextKerningMetrics, 0.0};
    }
    return Kerning{run.kerning_mode, run.kerning_mode == kTextKerningManual ? finite_or_zero(run.kerning) : 0.0};
  });
  for (std::size_t unit = 0; unit < text.size(); ++unit) {
    const auto number = unsaid[unit] ? std::nullopt : numbers[unit];
    // One entry per numbered letter and one per stretch without, as Photoshop writes them.
    if (!number.has_value() && !result.numbers.empty() && !result.numbers.back().kerning.has_value()) {
      ++result.numbers.back().length;
    } else {
      result.numbers.push_back(TextKernNumber{1, number});
    }
  }
  return result;
}

}  // namespace patchy::psd
