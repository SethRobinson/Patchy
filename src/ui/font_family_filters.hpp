#pragma once

// The font picker's Recent list (GitHub issue 569), its Favorites (GitHub issue 630) and its Style
// and Language filters (GitHub issue 570): persisted choices, the per-family style index and its
// on-disk cache. See docs/font-picker.md.

#include "core/font_style_class.hpp"

#include <QFontDatabase>
#include <QHash>
#include <QList>
#include <QLocale>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace patchy::ui {

// Persisted identifiers: never rename these keys or the tokens stored under them.
inline constexpr char kFontPickerRecentFamiliesKey[] = "ui/textFontPickerRecentFamilies";
inline constexpr char kFontPickerStyleFilterKey[] = "ui/textFontPickerStyleFilter";
inline constexpr char kFontPickerLanguageFilterKey[] = "ui/textFontPickerLanguageFilter";
inline constexpr char kFontPickerFavoriteFamiliesKey[] = "ui/textFontPickerFavoriteFamilies";
inline constexpr char kFontPickerFavoritesOnlyKey[] = "ui/textFontPickerFavoritesOnly";  // bool
// The height in pixels of the pane above the font list (Recent), as the user last dragged its
// divider (int; absent until then).
inline constexpr char kFontPickerRecentPaneHeightKey[] = "ui/textFontPickerRecentPaneHeight";
inline constexpr int kMaxRecentFontFamilies = 8;

// The Style combo's entries, in combo order.
enum class FontStyleFilter : std::uint8_t {
  all,
  serif,
  sans_serif,
  slab_serif,
  script,
  decorative,
  symbol,
  monospace,
  variable,
  other,  // no usable style class (GitHub issue 570 follow-up); appended, tokens never move
};

[[nodiscard]] std::span<const FontStyleFilter> font_style_filters() noexcept;
// The settings token ("all", "serif", "sans-serif", ...).
[[nodiscard]] QString font_style_filter_token(FontStyleFilter filter);
[[nodiscard]] FontStyleFilter font_style_filter_from_token(const QString& token);
// Whether the filter needs a family's font tables (everything but All Styles and Monospace).
[[nodiscard]] bool font_style_filter_reads_tables(FontStyleFilter filter) noexcept;

// The Language combo's settings token: the WritingSystem enum key ("Latin", "Cyrillic"), "all"
// for All Languages. nullopt (All Languages) for an unknown token.
[[nodiscard]] QString writing_system_token(QFontDatabase::WritingSystem system);
[[nodiscard]] std::optional<QFontDatabase::WritingSystem> writing_system_from_token(const QString& token);

// The Language combo's "Sort by Language" entry (GitHub issue 865 follow-up): every family, each
// under the header of one writing system, the user's own first. Persisted token; a WritingSystem
// enum key never holds a hyphen, so the two cannot collide. writing_system_from_token reads it as
// All Languages (it hides nothing).
inline constexpr char kFontLanguageSortToken[] = "by-language";
[[nodiscard]] bool is_language_sort_token(const QString& token);

// The writing system a locale writes in (its script; Vietnamese for Vietnamese), nullopt when
// none maps.
[[nodiscard]] std::optional<QFontDatabase::WritingSystem> writing_system_for_locale(const QLocale& locale);
// The user's own writing systems, the one listed first first: Patchy's UI language's when it is
// not Latin, then the system locale's when that is a different non-Latin one; with a Latin or
// unknown UI language, the system locale's alone (Latin included); else the UI language's.
[[nodiscard]] std::vector<QFontDatabase::WritingSystem> own_writing_systems(const QString& ui_language,
                                                                           const QLocale& system_locale);
// The same for the running app: LocalizationManager's current language and QLocale::system(),
// or the test override below.
[[nodiscard]] std::vector<QFontDatabase::WritingSystem> own_writing_systems();
// Tests: own_writing_systems() answers for this UI language and locale while the object lives.
class ScopedOwnWritingSystemsOverride {
public:
  ScopedOwnWritingSystemsOverride(const QString& ui_language, const QString& system_locale);
  ~ScopedOwnWritingSystemsOverride();
  ScopedOwnWritingSystemsOverride(const ScopedOwnWritingSystemsOverride&) = delete;
  ScopedOwnWritingSystemsOverride& operator=(const ScopedOwnWritingSystemsOverride&) = delete;
};

// The one writing system a family is listed under in Sort by Language (docs/font-picker.md,
// "Sort by Language"). Qt names every system a family covers and no main one, so: the user's own
// non-Latin system when the family covers it; else a CJK system (Japanese, Korean, Simplified,
// Traditional Chinese, first covered); else Latin for a wide Latin font (Latin with Greek or
// Cyrillic); else its script beyond Latin and Latin's usual companions (Greek, Cyrillic,
// Armenian, Georgian, Vietnamese, Ogham, Runic), the one the fewest installed families cover when
// it has several; else Latin; else the companion fewest families cover; else Symbol. `family_counts` maps a system (as int)
// to the number of installed families that cover it.
[[nodiscard]] QFontDatabase::WritingSystem primary_writing_system(
    const QList<QFontDatabase::WritingSystem>& systems, std::span<const QFontDatabase::WritingSystem> own,
    const QHash<int, int>& family_counts);

struct FontLanguageGroups {
  // The sections with at least one family, in list order: `own` first, then by translated name
  // (QFontDatabase::writingSystemName, as the Language combo sorts), Symbol last.
  std::vector<QFontDatabase::WritingSystem> order;
  QHash<QString, QFontDatabase::WritingSystem> primary;  // family -> its section
};
// Groups `families` (writing systems from `systems_of`, QFontDatabase::writingSystems in the app).
[[nodiscard]] FontLanguageGroups group_families_by_language(
    const QStringList& families, std::span<const QFontDatabase::WritingSystem> own,
    const std::function<QList<QFontDatabase::WritingSystem>(const QString&)>& systems_of);

// The stored Recent list, most recent first. It may name families no longer installed; the
// picker leaves those out.
[[nodiscard]] QStringList stored_recent_font_families();
// Moves `family` to the front of the stored list (no repeats, at most kMaxRecentFontFamilies).
void record_recent_font_family(const QString& family);
// Takes `family` out of the stored Recent list (the Recent row's remove button).
void remove_recent_font_family(const QString& family);

// The stored Favorites, in the order they were added. Like the Recent list it may name families
// no longer installed; the picker leaves those out.
[[nodiscard]] QStringList stored_favorite_font_families();
// Adds or removes `family`; returns whether it is a favorite afterwards.
bool set_favorite_font_family(const QString& family, bool favorite);

struct FontFamilyTraits {
  FontStyleCategory category{FontStyleCategory::unknown};
  bool variable{false};  // the face carries an fvar table
};

// The per-family style answers, read lazily from each family's OS/2 and fvar tables (QRawFont,
// so every platform's font engine answers) and cached in memory and in font-style-cache.txt in
// the app's local data folder. A cache entry holds while the family's style list is unchanged.
class FontStyleIndex {
public:
  static FontStyleIndex& instance();

  // nullopt when the family has not been read yet (the disk cache loads on first use).
  [[nodiscard]] std::optional<FontFamilyTraits> cached(const QString& family);
  // Reads the family's tables (one font engine load) and remembers the answer.
  FontFamilyTraits classify(const QString& family);
  [[nodiscard]] bool fixed_pitch(const QString& family);
  [[nodiscard]] bool matches(FontStyleFilter filter, const QString& family, const FontFamilyTraits& traits);

  // Writes the disk cache when classify added anything since the last save.
  void save();
  // Tests: forget everything in memory and on disk.
  void clear();

private:
  struct Entry {
    FontFamilyTraits traits;
    QString signature;   // QFontDatabase::styles(family), joined
    bool checked{false};  // signature compared against the installed family this session
  };
  void load();
  [[nodiscard]] static QString cache_path();

  QHash<QString, Entry> entries_;
  QHash<QString, bool> fixed_pitch_;
  bool loaded_{false};
  bool dirty_{false};
};

}  // namespace patchy::ui
