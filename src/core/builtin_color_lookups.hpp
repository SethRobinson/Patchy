#pragma once

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace patchy {

// Patchy's own Color Lookup looks (docs/builtin-luts.md). Each is a formula of plain
// arithmetic on sRGB-encoded 0..1 channels, sampled straight into a .cube table: never
// edited node by node, never derived from an image (docs/legal-constraints.md, "Adjustment
// layers"). The repository ships the tables as packaging/luts/<id>.cube; the test
// builtin_color_lookup_files_match_their_formulas regenerates each and compares the bytes.
struct BuiltinColorLookup {
  // Persisted: the file stem ("patchy-warm"), and through the file name it is the
  // LUT3DFileName a document embeds. Never renamed, reused or removed once shipped.
  const char* id;
  // Display name, a PATCHY_TRANSLATE_NOOP("QObject", ...) string; the .cube TITLE.
  const char* name;
};

// Grid points per axis of the shipped tables (docs/builtin-luts.md, "Grid").
inline constexpr int kBuiltinColorLookupGridSize = 17;

// Every built-in look, in the order the Color Lookup dialog lists them.
[[nodiscard]] std::span<const BuiltinColorLookup> builtin_color_lookups() noexcept;
// The look with this id, or nullptr.
[[nodiscard]] const BuiltinColorLookup* find_builtin_color_lookup(std::string_view id) noexcept;
// The look's file name: id + ".cube".
[[nodiscard]] std::string builtin_color_lookup_file_name(const BuiltinColorLookup& look);
// The look's output for one color, all channels 0..1. Deterministic on every toolchain:
// + - * / and comparisons only.
[[nodiscard]] std::array<double, 3> builtin_color_lookup_color(const BuiltinColorLookup& look, double red,
                                                               double green, double blue);
// The look's .cube file text, byte for byte what packaging/luts holds: two comment lines,
// TITLE, LUT_3D_SIZE, then one row per node, red fastest, five decimals, "\n" line ends.
[[nodiscard]] std::string builtin_color_lookup_cube_text(const BuiltinColorLookup& look);

}  // namespace patchy
