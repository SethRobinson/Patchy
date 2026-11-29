#pragma once

// G'MIC's English filter text (filter and folder names, parameter labels, choice entries,
// notes) shown in the UI language, from translations/gmic/gmic_<code>.ts compiled to
// gmic_<code>.qm. Display only: filter ids, parameter names and choice labels that
// scripts see stay G'MIC's English. A string the catalog lacks shows in English.
// See docs/gmic-translations.md; scripts/dev/gmic/gmic_translations.py mirrors the rules.

#include <QString>

#include <string>
#include <string_view>

namespace patchy::ui {

// False for text that stays as G'MIC writes it: no run of two letters, or only units
// ("1x1", "50%", "R", "45 deg.").
[[nodiscard]] bool gmic_text_needs_translation(const QString& text);

// `english` in the current UI language. A filter's own context (`gmic:<filter_id>`)
// wins over the shared one.
[[nodiscard]] QString gmic_display_text(std::string_view filter_id, const std::string& english);

// A folder name, from the folder names' own context.
[[nodiscard]] QString gmic_display_folder(const std::string& english);

// A note: like gmic_display_text, and a credit line ("Author: <i>...</i>. Latest Update:
// <i>...</i>.") is filled from its translated template with the names and date as written.
[[nodiscard]] QString gmic_display_note(std::string_view filter_id, const std::string& english);

// Whether `english` has a translation in the current language's G'MIC catalog (after the
// credit-line templates for notes). For tests.
[[nodiscard]] bool gmic_display_text_is_translated(std::string_view filter_id, const std::string& english,
                                                   bool note);
[[nodiscard]] bool gmic_folder_is_translated(const std::string& english);

}  // namespace patchy::ui
