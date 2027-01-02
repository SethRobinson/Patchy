#pragma once

// A small TrueType font with two pictures in COLR version 0 layers, written out here so that a test of
// emoji knows every shape in it and needs no font of the machine. 1000 units to the em.
//
// - U+1F600, the card: a yellow rectangle, 1.1 em by 0.9 em, with a green one on it.
// - U+2764, the kite: a red one, 1.2 em by 0.85 em. The plain outline of its glyph is a smaller rectangle,
//   as the one of Segoe UI Emoji's red heart is lower than its picture, so an engine that keeps to the
//   plain outline cuts all four points of it.
// - "#": a plain rectangle in the colour of the text.
// Both pictures are 1.3 em wide with the room around them.

#include <QByteArray>

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

namespace patchy::test {

inline constexpr const char* kLayeredEmojiFamily = "Patchy Layered Emoji";
inline constexpr double kLayeredEmojiAdvance = 1.3;
inline constexpr double kLayeredCardArea = 1.1 * 0.9;
inline constexpr double kLayeredKiteArea = 1.2 * 0.85 / 2.0;

inline QByteArray layered_emoji_font() {
  struct Bytes {
    QByteArray data;
    Bytes& u8(std::uint32_t value) {
      data.append(static_cast<char>(value & 0xFFU));
      return *this;
    }
    Bytes& u16(std::int64_t value) {
      const auto bits = static_cast<std::uint32_t>(value);
      return u8(bits >> 8U).u8(bits);
    }
    Bytes& u32(std::uint64_t value) {
      return u16(static_cast<std::int64_t>((value >> 16U) & 0xFFFFU)).u16(static_cast<std::int64_t>(value & 0xFFFFU));
    }
    Bytes& list(std::initializer_list<int> values) {
      for (const int value : values) {
        u16(value);
      }
      return *this;
    }
  };
  using Outline = std::vector<std::pair<int, int>>;  // one contour, clockwise
  struct Glyph {
    int advance;
    Outline outline;
  };
  const auto rectangle = [](int left, int bottom, int right, int top) {
    return Outline{{left, bottom}, {left, top}, {right, top}, {right, bottom}};
  };
  const Outline kite{{50, 200}, {650, 750}, {1250, 200}, {650, -100}};
  const std::vector<Glyph> glyphs = {
      {500, rectangle(50, 0, 450, 700)},         // .notdef
      {300, {}},                                 // space
      {700, rectangle(100, 0, 600, 700)},        // #
      {1300, rectangle(100, -100, 1200, 800)},   // the card's plain outline
      {1300, rectangle(150, 0, 1150, 600)},      // the kite's
      {1300, rectangle(100, -100, 1200, 800)},   // layers: the card, the one on it, the kite
      {1300, rectangle(400, 100, 900, 600)},
      {1300, kite},
  };
  const auto count = static_cast<int>(glyphs.size());

  Bytes glyf;
  Bytes loca;
  Bytes hmtx;
  for (const auto& glyph : glyphs) {
    loca.u32(static_cast<std::uint64_t>(glyf.data.size()));
    int left = 0;
    if (!glyph.outline.empty()) {
      const auto [low_x, high_x] = std::minmax_element(glyph.outline.begin(), glyph.outline.end());
      const auto by_y = [](const auto& one, const auto& other) { return one.second < other.second; };
      const auto [low_y, high_y] = std::minmax_element(glyph.outline.begin(), glyph.outline.end(), by_y);
      left = low_x->first;
      glyf.list({1, low_x->first, low_y->second, high_x->first, high_y->second});
      glyf.u16(static_cast<int>(glyph.outline.size()) - 1).u16(0);
      for (std::size_t point = 0; point < glyph.outline.size(); ++point) {
        glyf.u8(1);  // on the curve, both steps in two bytes
      }
      for (const bool vertical : {false, true}) {
        int at = 0;
        for (const auto& [x, y] : glyph.outline) {
          glyf.u16((vertical ? y : x) - at);
          at = vertical ? y : x;
        }
      }
      while (glyf.data.size() % 4 != 0) {
        glyf.u8(0);
      }
    }
    hmtx.u16(glyph.advance).u16(left);
  }
  loca.u32(static_cast<std::uint64_t>(glyf.data.size()));

  Bytes head;
  head.u32(0x00010000).u32(0x00010000).u32(0).u32(0x5F0F3CF5).u16(0x0003).u16(1000);
  head.u32(0).u32(0xE0000000).u32(0).u32(0xE0000000);
  head.list({0, -100, 1250, 800, 0, 8, 2, 1, 0});
  Bytes hhea;
  hhea.u32(0x00010000).list({900, -200, 0, 1300, 0, 50, 1250, 1, 0, 0, 0, 0, 0, 0, 0, count});
  Bytes maxp;
  maxp.u32(0x00010000).list({count, 4, 1, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0});
  Bytes os2;
  os2.list({4, 900, 400, 5, 0, 650, 600, 0, 75, 650, 600, 0, 350, 50, 300, 0});
  for (int index = 0; index < 10; ++index) {
    os2.u8(index == 0 ? 2U : 0U);
  }
  os2.u32(1).u32(0x02000000).u32(0).u32(0);
  os2.data.append("PTCY");
  os2.list({0x40, 0x20, 0xFFFF, 900, -200, 0, 900, 200});
  os2.u32(1).u32(0).list({500, 700, 0, 0x20, 1});

  // Format 4 for the first plane, format 12 for all of it.
  Bytes first_plane;
  const std::array<std::array<int, 2>, 4> segments = {{{0x20, 1}, {0x23, 2}, {0x2764, 4}, {0xFFFF, 0}}};
  first_plane.list({4, 16 + 8 * static_cast<int>(segments.size()), 0, 2 * static_cast<int>(segments.size()), 8, 2, 0});
  for (const auto& segment : segments) {
    first_plane.u16(segment[0]);
  }
  first_plane.u16(0);
  for (const auto& segment : segments) {
    first_plane.u16(segment[0]);
  }
  for (const auto& segment : segments) {
    first_plane.u16(segment[1] - segment[0]);
  }
  for (std::size_t index = 0; index < segments.size(); ++index) {
    first_plane.u16(0);
  }
  Bytes cmap;
  cmap.list({0, 2, 3, 1}).u32(20).list({3, 10}).u32(20 + static_cast<std::uint64_t>(first_plane.data.size()));
  cmap.data.append(first_plane.data);
  cmap.list({12, 0}).u32(16 + 4 * 12).u32(0).u32(4);
  for (const auto& [code, glyph] : {std::pair{0x20U, 1U}, {0x23U, 2U}, {0x2764U, 4U}, {0x1F600U, 3U}}) {
    cmap.u32(code).u32(code).u32(glyph);
  }

  Bytes names;
  Bytes texts;
  const auto family = QByteArray(kLayeredEmojiFamily);
  const std::array<std::pair<int, QByteArray>, 6> entries = {{{1, family},
                                                              {2, "Regular"},
                                                              {3, family + " 1"},
                                                              {4, family},
                                                              {5, "Version 1.0"},
                                                              {6, "PatchyLayeredEmoji-Regular"}}};
  for (const auto& [id, text] : entries) {
    names.list({3, 1, 0x409, id, static_cast<int>(text.size()) * 2, static_cast<int>(texts.data.size())});
    for (const char letter : text) {
      texts.u16(letter);
    }
  }
  Bytes name;
  name.list({0, static_cast<int>(entries.size()), 6 + static_cast<int>(names.data.size())});
  name.data.append(names.data).append(texts.data);
  Bytes post;
  post.u32(0x00030000).u32(0).list({-100, 50}).u32(0).u32(0).u32(0).u32(0).u32(0);

  Bytes colr;
  colr.list({0, 2}).u32(14).u32(14 + 12).u16(3);
  colr.list({3, 0, 2, 4, 2, 1});
  colr.list({5, 0, 6, 1, 7, 2});
  Bytes cpal;
  cpal.list({0, 3, 1, 3}).u32(14).u16(0);
  for (const auto& [red, green, blue] : {std::array{255U, 200U, 0U}, {0U, 140U, 60U}, {230U, 20U, 40U}}) {
    cpal.u8(blue).u8(green).u8(red).u8(255);
  }

  const std::vector<std::pair<QByteArray, QByteArray>> tables = {
      {"COLR", colr.data}, {"CPAL", cpal.data}, {"OS/2", os2.data},  {"cmap", cmap.data},
      {"glyf", glyf.data}, {"head", head.data}, {"hhea", hhea.data}, {"hmtx", hmtx.data},
      {"loca", loca.data}, {"maxp", maxp.data}, {"name", name.data}, {"post", post.data}};
  const auto sum_of = [](const QByteArray& data) {
    std::uint32_t sum = 0;
    for (qsizetype at = 0; at < data.size(); at += 4) {
      std::uint32_t word = 0;
      for (qsizetype byte = 0; byte < 4; ++byte) {
        word = (word << 8U) | (at + byte < data.size() ? static_cast<unsigned char>(data[at + byte]) : 0U);
      }
      sum += word;
    }
    return sum;
  };
  Bytes font;
  font.u32(0x00010000).list({static_cast<int>(tables.size()), 128, 3, static_cast<int>(tables.size()) * 16 - 128});
  auto offset = static_cast<std::uint64_t>(12 + tables.size() * 16);
  QByteArray body;
  for (const auto& [tag, data] : tables) {
    font.data.append(tag);
    font.u32(sum_of(data)).u32(offset + static_cast<std::uint64_t>(body.size())).u32(static_cast<std::uint64_t>(data.size()));
    body.append(data);
    while (body.size() % 4 != 0) {
      body.append('\0');
    }
  }
  font.data.append(body);
  return font.data;
}

}  // namespace patchy::test
