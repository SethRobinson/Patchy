#pragma once

#include <QColor>

#include <functional>
#include <optional>

class QWidget;

namespace patchy::ui {

// Quick Mask Options (GitHub issue 801 follow-up, docs/selection-tools.md "Quick Mask"): which
// areas the overlay tints, and the overlay's color and opacity. Application-wide, like the
// paint direction they grew from.
inline constexpr int kDefaultQuickMaskOpacity = 50;

struct QuickMaskOptions {
  // false: the tint marks masked areas and black paint masks (the default).
  // true: the tint marks selected areas and black paint selects.
  bool selected_areas{false};
  // Always opaque; the opacity is its own value.
  QColor color{255, 0, 0};  // color-literal-ok: the user's Quick Mask color, red by default
  // Percent, 0 to 100.
  int opacity{kDefaultQuickMaskOpacity};

  friend bool operator==(const QuickMaskOptions&, const QuickMaskOptions&) = default;
};

// tools/quickMaskSelectedAreas, tools/quickMaskColor (#rrggbb) and tools/quickMaskOpacity.
// Persisted identifiers.
[[nodiscard]] QuickMaskOptions load_quick_mask_options();
void save_quick_mask_options(const QuickMaskOptions& options);

// The Quick Mask Options dialog. `changed` gets every choice as it is made, for a live
// preview. Returns the options on OK, nothing on Cancel (the caller puts the old ones back).
// Does not save.
[[nodiscard]] std::optional<QuickMaskOptions> request_quick_mask_options(
    QWidget* parent, const QuickMaskOptions& initial, std::function<void(const QuickMaskOptions&)> changed = {});

}  // namespace patchy::ui
