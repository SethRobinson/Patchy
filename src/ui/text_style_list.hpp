#pragma once

#include <QString>

class QComboBox;

namespace patchy::ui {

// Fills `combo` with the faces of `family`, each row in its own face: the style list of the options bar
// and of the Glyphs panel. A row's data is the style's name, empty for Regular. The current row becomes
// `preferred`, else the face the bold and italic flags name, else the one closest to `preferred`, else
// Regular. The caller blocks the combo's signals.
void fill_text_style_list(QComboBox& combo, const QString& family, const QString& preferred, bool fallback_bold = false,
                          bool fallback_italic = false);

// Writes the one translated row, Regular, again after a language switch.
void retranslate_text_style_list(QComboBox& combo);

}  // namespace patchy::ui
