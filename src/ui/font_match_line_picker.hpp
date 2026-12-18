#pragma once

// Find Matching Font, Pick One Line (docs/font-matching.md): the comparison needs one line of
// text, so for a selection that holds several the user marks the line by hand. The selection is
// shown enlarged and the user drags a box around one line; that box of the selected pixels is
// then the reference. Nothing here looks for text: the box is only what the user drew
// (docs/legal-constraints-scanning.md, "Font matching").

#include <QImage>
#include <QRect>

#include <optional>

class QWidget;

namespace patchy::ui {

// The largest box inside an image of `image_size` that a drag from `from` to `to` (both in image
// pixels, either order, either outside the image) marks. Empty when the drag covers less than
// kFontMatchLineMinimum pixels in either direction: a click, not a box.
inline constexpr int kFontMatchLineMinimum = 4;
[[nodiscard]] QRect font_match_line_box(const QSize& image_size, const QPoint& from, const QPoint& to);

// Shows `image` enlarged with `current` (a box picked before, or empty) marked, and returns the
// box the user dragged, in the image's pixels. Unset when closed without one.
[[nodiscard]] std::optional<QRect> request_font_match_line(QWidget* parent, const QImage& image,
                                                           const QRect& current = {});

}  // namespace patchy::ui
