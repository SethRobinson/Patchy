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
//
// Arabic is the one language whose family comes FIRST (Segoe UI, else Tahoma, the families
// Windows draws its own Arabic interface in). Arial has Arabic glyphs, so a family listed
// after it is never used for them, and Arial's Arabic is drawn so small beside its Latin
// that a 9 pt interface is hard to read. The Latin family stays in the list behind it.
// Because of this the first family is not always the Latin one: callers that rebuild the
// list on a language switch pass `windows_latin_ui_family`, not `font.family()`.
// Hebrew needs nothing: Arial's Hebrew matches its Latin.
[[nodiscard]] QStringList windows_ui_font_families(const QString& latin_family, const QString& language_code,
                                                   const QStringList& installed_families);

// The Latin interface family to rebuild the list from on a language switch: the installed
// candidate (`installed_ui_font_family`, which also finds a candidate the startup registered
// from its files), or, where the font database has none of them, the first of
// `current_families`.
[[nodiscard]] QString windows_latin_ui_family(const QStringList& current_families,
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

// The bundled families to offer for text whose font the web build lacks, best first: the ones
// that have the text's own script when it is Chinese, Japanese, Korean, Hebrew or Arabic, else
// Noto Sans. Every bundled fallback is in the list once.
[[nodiscard]] QStringList wasm_missing_font_fallback_families(const QString& text, const QString& language_code);

// The bundled family that draws a Hebrew or Arabic interface (wasm only): Noto Sans, the
// web interface font, has neither script. Liberation Sans carries Hebrew and Noto Naskh
// Arabic carries Arabic; both already ship in the web build. Empty for other languages.
[[nodiscard]] QStringList wasm_script_fallback_families(const QString& language_code);

// Registers `font_files` as application fonts when the font database has no family for
// Hebrew, and returns the families that added; does nothing and returns an empty list when
// the system already has one. Linux only in the app (main.cpp passes the Liberation Sans faces
// staged in `fonts-fallback`): Windows and macOS always carry Hebrew, the Flatpak runtime
// carries DejaVu and Liberation, the web build names its own family, but an AppImage or a
// distribution package on a system with no Hebrew font would draw a Hebrew interface as empty
// boxes. Arabic needs no such step: Noto Naskh Arabic is registered on every platform, and
// Qt's fallback reaches a registered font (`ui_script_fallback_fonts_draw_hebrew_and_arabic`).
//
// THE RULE: only when nothing else can draw the script. A file registered for a family the
// system installs replaces the system's faces of that family in Qt's listing (docs/fonts.md),
// and a system that has Liberation Sans has Hebrew already, so the two never meet.
QStringList register_hebrew_fallback_fonts_if_needed(const QStringList& font_files);

// The files to register as application fonts: empty whenever a candidate family is
// already installed (the normal case), and only the fallback family's files when none
// is, where an outlined PDF export beats having no UI font at all.
[[nodiscard]] QStringList ui_font_files_to_register(const QStringList& installed_families);

}  // namespace patchy::ui
