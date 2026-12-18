#pragma once

#include "core/font_substitutes.hpp"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

class QWidget;

namespace patchy::ui {

// Type > Resolve Missing Fonts (GitHub issue 169), Photoshop's Missing Fonts dialog: one row per
// family the document's text layers name but cannot draw, each with an installed replacement.
// MainWindow collects the rows and applies the answer (resolve_missing_fonts); this file owns
// only the dialog.

// Where `suggested` comes from (issue 463): a pair from the built-in substitute table or an
// installed default of the same font type (each with a "Suggested:" line under the name), or the
// face Qt falls back to (no line). no_symbol_match: a symbol font (Wingdings) with no installed
// font of the same codes; the row starts unticked with a line saying so, since a text font would
// turn its pictures into letters. A table pair is metric ("same character widths"), newer_release
// ("same design, newer release", issue 774) or lookalike ("similar design"). Not persisted.
enum class MissingFontSuggestion { fallback, metric, newer_release, lookalike, same_type, no_symbol_match };

// One installed stand-in the built-in rules offer for a missing font (a table pair or the
// same-type default), listed with its reason in the "Suggested" section of the row's picker
// (GitHub issue 692).
struct MissingFontCandidate {
  QString family;
  MissingFontSuggestion kind{MissingFontSuggestion::lookalike};  // metric, newer_release, lookalike or same_type
  FontClass font_type{FontClass::unknown};                       // the missing font's type, for same_type
  bool font_match{false};  // a stand-in FontMatch measured (docs/open-fonts.md, "Stand-ins"), a lookalike
};

// What FontMatch (the built-in list of font names, docs/open-fonts.md "Stand-ins") says about a
// missing font whose row starts on no FontMatch stand-in and no hand-written pair, shown under the
// row so a default suggestion never looks like a match. none: nothing to say (the font itself is
// free to download, a symbol font, an installed font without the glyphs, or the hand-written table
// lists the font).
// download: `font_match_family` looks closest and is free to download. no_close_match: known, but
// no open font looks close. unknown: not in the list. By name only; not persisted.
enum class FontMatchStatus { none, download, no_close_match, unknown };

// What the user had set in a row when a download made the dialog open again.
struct MissingFontRowState {
  bool ticked{true};
  QString picked_by_hand{};  // the family, empty when the picker still showed its own start
};

struct MissingFontEntry {
  QString family;          // as the text layers name it
  bool no_glyphs{false};   // installed, but draws none of the text it is asked for
  int layer_count{0};      // text layers that use it
  QString suggested;       // the installed family the picker starts on
  // Where the built-in recommendation comes from (`recommended`), whatever the picker starts on.
  MissingFontSuggestion suggestion{MissingFontSuggestion::fallback};
  FontClass font_type{FontClass::unknown};  // the missing font's type, for same_type
  // Remembered replacements (GitHub issue 692, ui/font_replacement_memory.hpp). chosen_before:
  // `suggested` is the font chosen for this missing font the last time, so the row says "Chosen
  // before" in place of its "Suggested" line and starts ticked even for a symbol font.
  bool chosen_before{false};
  QString recommended{};                 // the built-in recommendation: `suggested` with nothing remembered
  QStringList chosen_before_families{};  // every remembered family still installed, most often chosen first
  std::vector<MissingFontCandidate> candidates{};  // every installed built-in candidate, best first
  std::optional<MissingFontRowState> kept{};       // from before a download
  FontMatchStatus font_match{FontMatchStatus::none};
  QString font_match_family{};  // with FontMatchStatus::download: the open font to download
};

struct MissingFontsDialogResult {
  // text_font_replacement_key(family) -> the installed family chosen for it. Unticked rows are
  // absent.
  QHash<QString, QString> replacements;
  // The keys of the ticked rows whose font was picked by hand (in the picker's list, or a name
  // typed into it), even when the pick is the font the row started on (issue 692 follow-up).
  QSet<QString> picked_by_hand;
  // The "Don't show when opening documents" box, inverted (imports/showMissingFontsDialog).
  bool show_on_open{true};
  // The Download Fonts button added a font: nothing was chosen yet, and the caller lists the
  // missing fonts again (docs/open-fonts.md).
  bool fonts_added{false};
  // With fonts_added: the rows the user changed, by text_font_replacement_key(family).
  QHash<QString, MissingFontRowState> kept_rows{};
};

// The offer of open fonts above the dialog's buttons. Nothing is downloaded before its button and
// then the Download Fonts window's own button are clicked.
struct MissingFontsDownloadOffer {
  QStringList names{};  // the fonts offered; none shows no offer
  std::function<bool(QWidget*)> run{};  // opens the window; true when a font was added
};

// Each row's name label (missingFontName<N>) shows a name with a style as the family and the style
// in brackets ("Museo Sans Rounded (500)"); this property holds the whole name.
inline constexpr const char* kMissingFontFullNameProperty = "patchyMissingFontFullName";

// The row layout (GitHub issue 774 follow-up 3, the reporter's numbers). kMissingFontColumnGap: the
// space between the name column and the "Replace with:" column, in logical pixels.
inline constexpr int kMissingFontColumnGap = 50;
// The replacement picker has a fixed width: the larger of kMissingFontPickerMinimumWidth and the
// width that shows a family name of kMissingFontPickerNameLength capital W in the picker's font
// (Seth: it must hold the longest font name made of capital Ws). 31 is the longest family name
// Windows GDI keeps (LF_FACESIZE 32 with its terminator), the limit font makers design family
// names to. It is not a hard limit everywhere: the font lists Patchy reads (DirectWrite, fontconfig,
// CoreText, fonts added to Patchy) have no fixed cap, so a longer name shows from its start with
// the whole name in the field's tooltip. The open list is not limited.
inline constexpr int kMissingFontPickerMinimumWidth = 230;
inline constexpr int kMissingFontPickerNameLength = 31;
// nullopt when cancelled. `show_on_open` seeds the "Don't show" box; a cancel still reports it
// through `show_on_open_out`, since that box is about the dialog itself, not the fonts.
[[nodiscard]] std::optional<MissingFontsDialogResult> run_missing_fonts_dialog(
    QWidget* parent, const std::vector<MissingFontEntry>& fonts, bool show_on_open, bool* show_on_open_out = nullptr,
    const MissingFontsDownloadOffer& download = {});

// The question before editing text whose fonts cannot draw it: a font list for each of `fonts`,
// starting on its suggestion, and Download Fonts when `downloads` describes open fonts that fit. On
// `edit`, `result` holds the pick for every font and which were made by hand; on `download`, the
// picks made by hand so far are its kept_rows. `text` is what the fonts have to draw.
enum class MissingFontEditAnswer { cancel, edit, download };
[[nodiscard]] MissingFontEditAnswer run_missing_font_edit_prompt(QWidget* parent,
                                                                 const std::vector<MissingFontEntry>& fonts,
                                                                 const QString& text, const QStringList& downloads,
                                                                 MissingFontsDialogResult& result);

}  // namespace patchy::ui
