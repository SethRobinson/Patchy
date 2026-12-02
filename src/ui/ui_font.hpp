#pragma once

#include <QString>
#include <QStringList>

#include <vector>

namespace patchy::ui {

// The Windows UI-font choice, split out of main.cpp so the rule below is testable.
//
// THE RULE: never register a font FILE for a family Windows already installs. An
// application font's engine carries no file name in its QFontEngine::FaceId, and
// QPdfEngine embeds a font only when it has one; for an application font it silently
// falls back to drawing every glyph as a filled path, so an editable PDF export loses all
// its text for that family (it re-imports as shape layers). Patchy registered
// C:/Windows/Fonts/{arial,segoeui,calibri}*.ttf unconditionally until August 2026, which
// is exactly what happened to Segoe UI text. See docs/fonts.md.
struct UiFontCandidate {
  QString family;
  QStringList files;  // the files that provide the family where Windows lacks it
};

// Preference order: Arial, Segoe UI, Calibri.
[[nodiscard]] std::vector<UiFontCandidate> windows_ui_font_candidates();

// The first candidate family present in `installed_families`, or an empty string when
// none is installed.
[[nodiscard]] QString installed_ui_font_family(const QStringList& installed_families);

// Windows: the family list for the interface font, the Latin UI family first and then,
// for a Chinese, Japanese or Korean interface, the installed family Windows itself uses
// for that language's interface (Microsoft JhengHei UI for Traditional Chinese,
// Microsoft YaHei UI for Simplified, Yu Gothic UI for Japanese, Malgun Gothic for Korean;
// an older name when that one is missing).
//
// THE RULE: Arial has no CJK glyphs, so without a second family Qt's own fallback picks
// one, which for Traditional Chinese is MingLiU, a Ming (serif) face that reads poorly at
// interface sizes. The family is a system font named, never a file registered or
// bundled: Microsoft's fonts are licensed with Windows, and an application font cannot be
// embedded in a PDF (the rule above). Other languages, and a system with none of the
// language's families, get the Latin family alone, which leaves Qt's fallback as before.
// `language_code` is a LocalizationManager catalog code.
[[nodiscard]] QStringList windows_ui_font_families(const QString& latin_family, const QString& language_code,
                                                   const QStringList& installed_families);

// The bundled CJK families, ordered so the active UI language's own glyph shapes win
// (wasm only; every other platform has system fonts and Qt's own fallback).
//
// THE RULE: Japanese, Simplified Chinese and Traditional Chinese share most Han
// codepoints, and Qt's per-glyph fallback takes the FIRST family in the list that has
// the glyph. Korean leads with NanumGothic; other languages append it for Hangul.
// An order that ignores the UI language renders, say, a Simplified sentence
// in Japanese shapes with only the Simplified-only characters in Chinese shapes, which
// is worse than either alone. `language_code` is a LocalizationManager catalog code.
[[nodiscard]] QStringList wasm_cjk_fallback_families(const QString& language_code);

// The bundled family that draws a Hebrew or Arabic interface (wasm only): Noto Sans, the
// web interface font, has neither script. Liberation Sans carries Hebrew and Noto Naskh
// Arabic carries Arabic; both already ship in the web build. Empty for other languages.
[[nodiscard]] QStringList wasm_script_fallback_families(const QString& language_code);

// The files to register as application fonts: empty whenever a candidate family is
// already installed (the normal case), and only the fallback family's files when none
// is, where an outlined PDF export beats having no UI font at all.
[[nodiscard]] QStringList ui_font_files_to_register(const QStringList& installed_families);

}  // namespace patchy::ui
