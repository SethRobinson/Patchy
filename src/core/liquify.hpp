#pragma once

#include "core/pixel_buffer.hpp"
#include "core/layer.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace patchy {

// Manual Liquify tools only. Face detection and landmark-driven deformation are
// deliberately outside this model; see docs/liquify.md for the patent boundary.
enum class LiquifyTool {
  ForwardWarp,
  Reconstruct,
  Smooth,
  TwirlClockwise,
  TwirlCounterClockwise,
  Pucker,
  Bloat,
  FreezeMask,
  ThawMask,
};

class LiquifyMesh;

// The node values a run of edits replaced, kept in tiles of kTileNodes by kTileNodes
// nodes so a brush stroke on a fine grid costs what it touched and not a copy of the
// whole field. LiquifyMesh fills it and swaps it back (the workspace's undo steps).
class LiquifyMeshPatch {
public:
  static constexpr int kTileNodes = 32;

  [[nodiscard]] bool empty() const noexcept { return tiles_.empty(); }
  // The bytes the saved node values take.
  [[nodiscard]] std::size_t byte_size() const noexcept;

private:
  friend class LiquifyMesh;
  static constexpr std::size_t kTileValues = static_cast<std::size_t>(kTileNodes) * kTileNodes;

  int columns_{0};
  int rows_{0};
  // Tile numbers in the order they were taken; tile i's values start at i * kTileValues.
  std::vector<std::int32_t> tiles_;
  std::vector<std::uint8_t> taken_;
  std::vector<std::int32_t> displacement_x_256_;
  std::vector<std::int32_t> displacement_y_256_;
  std::vector<std::uint8_t> freeze_mask_;
};

// A bounded inverse-displacement field. Nodes use signed 24.8 fixed-point
// offsets so a completed gesture and its rendered pixels stay deterministic
// across toolchains. The field is normalized when rendered, allowing the UI to
// edit a small proxy and apply the same deformation to the full-resolution layer.
class LiquifyMesh {
public:
  using ProgressCallback = std::function<bool(int completed_rows, int total_rows)>;

  LiquifyMesh() = default;
  // One node per `node_spacing` mesh pixels on each axis, at most `maximum_nodes_per_axis`
  // (itself held to kNodeLimit). The defaults are the grid every pinned digest was made
  // with. `smooth_reach` is how many nodes away Smooth looks for its neighbors: 1 is the
  // four-neighbor average; more keeps the brush as strong on a finer grid (the far four
  // and the near four together).
  LiquifyMesh(int width, int height, int maximum_nodes_per_axis = 129, int node_spacing = 8, int smooth_reach = 1);
  static constexpr int kNodeLimit = 4097;

  [[nodiscard]] int width() const noexcept;
  [[nodiscard]] int height() const noexcept;
  [[nodiscard]] int columns() const noexcept;
  [[nodiscard]] int rows() const noexcept;
  [[nodiscard]] bool is_identity() const noexcept;
  // True when any node carries freeze protection (the workspace skips its blue
  // overlay pass otherwise).
  [[nodiscard]] bool has_frozen_nodes() const noexcept;

  // Applies one sampled gesture. Size is a DIAMETER in mesh pixels; pressure
  // and density use the familiar 1..100 percent brush ranges.
  // `record`, when given, first takes the values of every node tile the stroke
  // reaches that it does not hold yet, so one patch collects a whole gesture.
  void apply_stroke(LiquifyTool tool, double from_x, double from_y,
                    double to_x, double to_y, double size,
                    double pressure, double density, LiquifyMeshPatch* record = nullptr);
  void reset();
  // Every node, for a step that changes the whole field (reset, reconstruct).
  [[nodiscard]] LiquifyMeshPatch whole_patch() const;
  // Exchanges the patch's node values with the mesh's: an undo, and the same call again
  // is the redo. Nothing for a patch of another grid.
  void swap_patch(LiquifyMeshPatch& patch);
  // The part of the mesh, in mesh pixels, whose displacement or freeze protection may have
  // changed since the last call (one node past every node an edit visited, since a node
  // shapes the field up to its neighbors), then forgets it. Empty when nothing changed.
  // The workspace re-renders only this part of its preview after a brush move.
  [[nodiscard]] Rect take_changed_bounds();
  // Moves every node's displacement `amount_percent` (0 to 100) of the way back to
  // identity, scaled by its freeze protection: a fully frozen node keeps its displacement
  // and the freeze mask itself is unchanged.
  void reconstruct(double amount_percent);

  [[nodiscard]] std::array<double, 2> displacement_at(double x,
                                                       double y) const;
  [[nodiscard]] double freeze_strength_at(double x, double y) const;
  // The freeze protection (0 to 255) of `region`'s pixels in a target of the given
  // size, row by row into `out` (`stride` bytes a row): freeze_strength_at for each
  // pixel without the per-pixel setup, and nothing but zeros to write where no node
  // is frozen. For the workspace's overlay on the part of the layer it shows.
  void freeze_mask_region(int target_width, int target_height, Rect region, std::uint8_t* out,
                          std::size_t stride) const;

  // Returns nullopt when the caller cancels through progress. RGB and RGBA
  // UInt8 inputs retain their exact format and dimensions.
  [[nodiscard]] std::optional<PixelBuffer> render(
      const PixelBuffer& source, ProgressCallback progress = {}) const;
  // The pixels render(source) has inside `region` (clipped to the source), byte for
  // byte, at the cost of that region only: the workspace's sharp view of the visible
  // part of a large layer. Progress counts the region's rows.
  [[nodiscard]] std::optional<PixelBuffer> render_region(
      const PixelBuffer& source, Rect region, ProgressCallback progress = {}) const;

private:
  [[nodiscard]] std::size_t node_index(int column, int row) const noexcept;
  void apply_dab(LiquifyTool tool, double center_x, double center_y,
                 double delta_x, double delta_y, double radius,
                 double pressure, double density, LiquifyMeshPatch* record);
  void record_tiles(LiquifyMeshPatch& patch, int first_column, int first_row, int last_column,
                    int last_row) const;

  int width_{0};
  int height_{0};
  int columns_{0};
  int rows_{0};
  int smooth_reach_{1};
  // False until a Freeze dab or a patch may have set a node: has_frozen_nodes then
  // answers without reading the mask.
  bool may_have_frozen_nodes_{false};
  // The nodes edits visited since take_changed_bounds: [first, last] on each axis, empty
  // while first > last.
  void note_changed_nodes(int first_column, int first_row, int last_column, int last_row) noexcept;
  int changed_first_column_{1};
  int changed_first_row_{1};
  int changed_last_column_{0};
  int changed_last_row_{0};
  std::vector<std::int32_t> displacement_x_256_;
  std::vector<std::int32_t> displacement_y_256_;
  std::vector<std::uint8_t> freeze_mask_;
};

}  // namespace patchy
