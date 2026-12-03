#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace patchy {

[[nodiscard]] inline std::string ascii_lower_copy(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return lower;
}

[[nodiscard]] inline std::string normalized_extension(std::string_view extension, bool keep_dot = true) {
  std::string normalized(extension);
  if (normalized.empty()) {
    return normalized;
  }
  if (normalized.front() == '.') {
    if (!keep_dot) {
      normalized.erase(normalized.begin());
    }
  } else if (keep_dot) {
    normalized.insert(normalized.begin(), '.');
  }
  return ascii_lower_copy(normalized);
}

// Photoshop names its own presets (patterns, styles, gradients) with a localization key and
// the English default after the first '=': "$$$/Presets/Patterns/Patterns_pat/TieDye=Tie Dye".
// Returns the text a user should see: that default, or the key's last segment when there is
// none. Any other name comes back unchanged. Files keep the raw name (GitHub issue 271).
[[nodiscard]] inline std::string photoshop_zstring_display_text(std::string_view name) {
  if (!name.starts_with("$$$/")) {
    return std::string(name);
  }
  const auto equals = name.find('=');
  if (equals == std::string_view::npos || equals + 1U >= name.size()) {
    const auto key = name.substr(0, equals);
    const auto slash = key.rfind('/');
    return std::string(key.substr(slash + 1U));
  }
  return std::string(name.substr(equals + 1U));
}

// A name is data, and Patchy's interface text is not: every Hebrew or Arabic string the
// interface translates carries a right-to-left isolate (U+2067 ... U+2069, see
// docs/localization.md, "Right-to-left languages") so it reads in order in a left-to-right
// window. A default name built from such text ("Layer 1", "Curves 2", "Path 3" in the
// user's language) must not keep those invisible characters in a saved file. Returns the
// UTF-8 text without each right-to-left isolate initiator and the terminator that closes it;
// other isolates (U+2066, U+2068) and an unmatched terminator stay as they are.
[[nodiscard]] inline std::string without_rtl_isolates(std::string text) {
  constexpr std::string_view kRightToLeftIsolate = "\xE2\x81\xA7";
  if (text.find(kRightToLeftIsolate) == std::string::npos) {
    return text;
  }
  std::string plain;
  plain.reserve(text.size());
  std::string open;  // one flag per open isolate: 'r' for a right-to-left one, 'o' for another
  for (std::size_t index = 0; index < text.size();) {
    const bool control = index + 2U < text.size() && text[index] == '\xE2' && text[index + 1U] == '\x81' &&
                         static_cast<unsigned char>(text[index + 2U]) >= 0xA6U &&
                         static_cast<unsigned char>(text[index + 2U]) <= 0xA9U;
    if (!control) {
      plain.push_back(text[index]);
      ++index;
      continue;
    }
    const auto last = static_cast<unsigned char>(text[index + 2U]);
    bool keep = true;
    if (last == 0xA7U) {
      open.push_back('r');
      keep = false;
    } else if (last == 0xA9U) {
      if (!open.empty()) {
        keep = open.back() != 'r';
        open.pop_back();
      }
    } else {
      open.push_back('o');
    }
    if (keep) {
      plain.append(text, index, 3U);
    }
    index += 3U;
  }
  return plain;
}

}  // namespace patchy
