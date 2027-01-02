#pragma once

// The keys that format text while it is being edited (GitHub issues 897 and 898,
// docs/text-edit-keys.md). They belong to the text editor, as Ctrl+B and Ctrl+I do: outside an
// edit the same keys run their application commands.

#include <QKeyEvent>

#include <cstdint>
#include <optional>

namespace patchy::ui {

enum class TextEditKey : std::uint8_t {
  AlignLeft,
  AlignCenter,
  AlignRight,
  Justify,
  JustifyAll,
  SizeUp,
  SizeDown,
  Bold,
  Italic,
  Underline,
  SmallCaps,
  AllCaps,
  AutoLeading,
  LeadingUp,
  LeadingDown,
  LeadingUpFine,
  LeadingDownFine,
  LeadingUpLarge,
  LeadingDownLarge,
  TrackingZero,
  // Tracking of the selected letters, or the kerning at the caret when nothing is selected.
  SpacingDown,
  SpacingUp,
  SpacingDownLarge,
  SpacingUpLarge,
  // Baseline shift: up raises the letters, to the right in vertical text.
  BaselineUp,
  BaselineDown,
  BaselineUpLarge,
  BaselineDownLarge,
};

enum class TextKeyPlatform : std::uint8_t { Windows, MacOS, Other };

[[nodiscard]] TextKeyPlatform current_text_key_platform() noexcept;

// What `event` does to text being edited; nullopt for every other key, a character AltGr types
// included. `selection` says whether letters are selected, `vertical` whether the arrow keys follow
// columns.
[[nodiscard]] std::optional<TextEditKey> text_edit_key(const QKeyEvent& event, bool selection, bool vertical,
                                                       TextKeyPlatform platform = current_text_key_platform());

// How far one press moves the setting: points, or 1/1000 em for the spacing of the letters. 0 for a
// key that is no step.
[[nodiscard]] int text_edit_key_step(TextEditKey key) noexcept;

// Holding the key goes on: the steps, not the settings that turn on and off.
[[nodiscard]] bool text_edit_key_repeats(TextEditKey key) noexcept;

}  // namespace patchy::ui
