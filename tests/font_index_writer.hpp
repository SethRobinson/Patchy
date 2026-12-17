#pragma once

// Writes a Google Fonts letter index (core/font_match_index.hpp) from letters a test draws, in the
// layout scripts/dev/make-open-font-index.py writes. Patchy has no zstd encoder, so the blocks are
// valid zstd frames that store their bytes as they are.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace patchy::test {

struct IndexLetter {
  std::int16_t advance = -32768;     // 1/1000 em; -32768: the style lacks it
  std::array<std::int16_t, 4> ink{};  // 1/96 em
  std::int8_t left = 0;              // of the picture, in index pixels from the pen
  std::int8_t top = 0;
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::vector<std::uint8_t> values;  // 0 to 15, row by row
};

struct IndexKern {
  char first = 0;
  char second = 0;
  std::int16_t value = 0;
};

struct IndexStyle {
  std::string family;
  std::string name;
  std::array<IndexLetter, 95> letters{};
  std::vector<IndexKern> kerning;  // sorted by first, then second
};

using IndexBytes = std::vector<std::uint8_t>;

inline void put_number(IndexBytes& out, std::uint32_t value, int size) {
  const auto at = out.size();
  out.resize(at + static_cast<std::size_t>(size));
  for (int i = 0; i < size; ++i) {
    out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
  }
}
inline void put_signed16(IndexBytes& out, std::int16_t value) { put_number(out, static_cast<std::uint16_t>(value), 2); }
inline void put_name(IndexBytes& out, const std::string& name) {
  put_number(out, static_cast<std::uint32_t>(name.size()), 1);
  out.insert(out.end(), name.begin(), name.end());
}

// One raw block; each style is written as a family of its own.
inline IndexBytes font_index_block(const std::vector<IndexStyle>& styles) {
  IndexBytes out;
  put_number(out, static_cast<std::uint32_t>(styles.size()), 2);
  for (const auto& style : styles) {
    put_name(out, style.family);
    put_number(out, 1, 2);
    put_name(out, style.name);
    put_number(out, 400, 2);
    put_number(out, 0, 1);
    for (const auto& letter : style.letters) {
      put_signed16(out, letter.advance);
    }
    for (std::size_t side = 0; side < 4; ++side) {
      for (const auto& letter : style.letters) {
        put_signed16(out, letter.ink[side]);
      }
    }
    for (const auto& letter : style.letters) {
      out.push_back(static_cast<std::uint8_t>(letter.left));
    }
    for (const auto& letter : style.letters) {
      out.push_back(static_cast<std::uint8_t>(letter.top));
    }
    for (const auto& letter : style.letters) {
      out.push_back(letter.width);
    }
    for (const auto& letter : style.letters) {
      out.push_back(letter.height);
    }
    put_number(out, static_cast<std::uint32_t>(style.kerning.size()), 2);
    for (const auto& pair : style.kerning) {
      out.push_back(static_cast<std::uint8_t>(pair.first - 32));
    }
    for (const auto& pair : style.kerning) {
      out.push_back(static_cast<std::uint8_t>(pair.second - 32));
    }
    for (const auto& pair : style.kerning) {
      put_signed16(out, pair.value);
    }
    IndexBytes pictures;
    for (const auto& letter : style.letters) {
      for (int y = 0; y < letter.height; ++y) {
        for (int x = 0; x < letter.width; x += 2) {
          const auto at = static_cast<std::size_t>(y) * letter.width + static_cast<std::size_t>(x);
          const int high = letter.values[at];
          const int low = x + 1 < letter.width ? letter.values[at + 1] : 0;
          pictures.push_back(static_cast<std::uint8_t>(high * 16 + low));
        }
      }
    }
    put_number(out, static_cast<std::uint32_t>(pictures.size()), 4);
    out.insert(out.end(), pictures.begin(), pictures.end());
  }
  return out;
}

inline IndexBytes stored_zstd_frame(const IndexBytes& raw) {
  IndexBytes out;
  out.reserve(raw.size() + 64U);
  put_number(out, 0xfd2fb528U, 4);
  put_number(out, 0xa0U, 1);  // one segment, the size in 4 bytes
  put_number(out, static_cast<std::uint32_t>(raw.size()), 4);
  constexpr std::size_t kMost = 100000;
  for (std::size_t at = 0; at < raw.size(); at += kMost) {
    const auto size = std::min(kMost, raw.size() - at);
    const bool last = at + size == raw.size();
    put_number(out, static_cast<std::uint32_t>(size << 3U) | (last ? 1U : 0U), 3);
    out.insert(out.end(), raw.begin() + static_cast<std::ptrdiff_t>(at),
               raw.begin() + static_cast<std::ptrdiff_t>(at + size));
  }
  return out;
}

inline IndexBytes font_index_file(const std::vector<IndexBytes>& raw_blocks, int styles, int pixels_per_em = 24) {
  IndexBytes out;
  out.reserve(64U + 8U * raw_blocks.size());
  put_number(out, 0x58494650U, 4);  // "PFIX"
  put_number(out, 1, 2);
  put_number(out, static_cast<std::uint32_t>(pixels_per_em), 2);
  put_number(out, static_cast<std::uint32_t>(styles), 4);
  put_number(out, static_cast<std::uint32_t>(styles), 4);
  out.insert(out.end(), 40, static_cast<std::uint8_t>('c'));
  put_number(out, static_cast<std::uint32_t>(raw_blocks.size()), 4);
  std::vector<IndexBytes> frames;
  for (const auto& raw : raw_blocks) {
    frames.push_back(stored_zstd_frame(raw));
    put_number(out, static_cast<std::uint32_t>(frames.back().size()), 4);
    put_number(out, static_cast<std::uint32_t>(raw.size()), 4);
  }
  for (const auto& frame : frames) {
    out.insert(out.end(), frame.begin(), frame.end());
  }
  return out;
}

}  // namespace patchy::test
