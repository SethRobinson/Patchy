#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Post-pass over a PDF written by Qt's PDF engine, which has no transparency groups,
// blend modes or soft masks (docs/pdf-editable-export.md). The editable export draws
// each layer or folder that needs one of those on a page of its own and leaves a marker
// where it belongs: a filled path in a colour no 8-bit paint can have. This pass turns
// every such page into a transparency group form XObject, replaces each marker with the
// `Do` that draws its group under an ExtGState carrying the blend mode, the opacity and
// the soft mask, and takes the group pages out of the page tree. Qt-free.

namespace patchy::pdf {

// A layer mask as the group's soft mask: 8-bit gray, drawn as a luminosity mask.
struct TransparencyGroupMask {
  int width{0};
  int height{0};
  std::vector<std::uint8_t> gray;  // width * height, top row first
  // Maps the image's unit square (PDF image space, y up) into the page's DEVICE space:
  // the coordinates Qt writes after the page matrix that opens every content stream.
  // PDF order (a b c d e f).
  std::array<double, 6> device_matrix{1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
  // The mask's value where the image does not reach (LayerMask::default_color).
  std::uint8_t outside{0};
};

struct TransparencyGroup {
  // Chosen by the writer, unique in the file, carried by the marker's colour.
  std::uint32_t id{0};
  // A PDF blend mode name without the slash ("Normal", "Multiply", ...).
  std::string blend_mode{"Normal"};
  double opacity{1.0};
  // /I: the group's objects blend with each other and not with what is behind the group.
  bool isolated{true};
  std::optional<TransparencyGroupMask> mask;
};

struct TransparencyPlan {
  // One entry per page Qt wrote, in file order: nullopt for a page of the document, else
  // the id of the group drawn on that page.
  std::vector<std::optional<std::uint32_t>> pages;
  std::vector<TransparencyGroup> groups;

  [[nodiscard]] bool empty() const noexcept { return groups.empty(); }
};

// The marker's fill colour as 16-bit components. The red is a constant that is not a
// multiple of 257, which no 8-bit colour widens to; green and blue carry the id.
struct TransparencyMarkerColor {
  std::uint16_t red{0};
  std::uint16_t green{0};
  std::uint16_t blue{0};
};
[[nodiscard]] TransparencyMarkerColor transparency_marker_color(std::uint32_t id) noexcept;

// Rewrites `bytes` as described above. False, with `bytes` untouched, when the file is
// not the shape Qt writes (one classic cross-reference table, one Flate or plain content
// stream per page, indirect page resources), a marker names no group of the plan, or a
// group of the plan has no page: the caller then exports again without groups.
[[nodiscard]] bool apply_transparency_groups(std::vector<std::uint8_t>& bytes, const TransparencyPlan& plan);

}  // namespace patchy::pdf
