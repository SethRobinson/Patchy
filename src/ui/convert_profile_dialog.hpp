#pragma once

#include "color/color_management.hpp"

#include <QString>

#include <cstdint>
#include <optional>
#include <vector>

class QWidget;

namespace patchy::ui {

// Edit > Convert to Color Profile (docs/rgb-profiles.md): the destination RGB profile and the
// conversion options.
struct ConvertProfileChoice {
  QString destination_path;               // empty = sRGB
  std::vector<std::uint8_t> destination;  // the profile bytes; empty = sRGB
  RenderingIntent intent{RenderingIntent::RelativeColorimetric};
  bool black_point_compensation{true};
};

// Shows the document's current profile and asks for a destination: sRGB, the RGB profiles
// installed on this computer, or a profile file. Remembers the choices under color/convert*.
[[nodiscard]] std::optional<ConvertProfileChoice> request_convert_to_profile(QWidget* parent,
                                                                             const QString& current_profile_name);

// What the user chose for one file in another RGB profile (docs/rgb-profiles.md, "Converting
// on open"): convert its pixels to sRGB with these options, or keep its values and profile.
struct RgbProfileOpenAnswer {
  bool convert{true};
  RenderingIntent intent{RenderingIntent::RelativeColorimetric};
  bool black_point_compensation{true};
};

// The question an interactive open asks while Preferences says "Ask every time": names the
// file's profile and offers Convert to sRGB or Keep Profile, in that order on every platform.
// `stored_colors_stay` adds the sentence that the file's text, shape, fill and adjustment
// layers and layer styles keep their stored colors (document_keeps_stored_colors), so Import
// Notes need not say it afterwards. Nullopt when cancelled, which cancels the open. With
// "Don't ask again" ticked the answer becomes the stored choice.
[[nodiscard]] std::optional<RgbProfileOpenAnswer> ask_rgb_profile_on_open(QWidget* parent, const QString& file_name,
                                                                          const QString& profile_name,
                                                                          bool stored_colors_stay = false);

}  // namespace patchy::ui
