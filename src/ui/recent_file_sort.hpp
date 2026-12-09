#pragma once

// The orders the Home Screen's Recent Files can be shown in (GitHub issue 793;
// docs/ui-conventions-menus-recent-list.md, "Sort order"). Binding limits from the patent record
// (docs/legal-constraints-interface.md, "Home Screen recent files"): the result is always one
// flat list, Type has no heading or section per extension, and every order is a fixed key of
// the file (when it was opened, its name, its extension, its size in bytes), never a count of
// uses or a prediction.

#include <QHash>
#include <QString>
#include <QStringList>

#include <optional>

namespace patchy::ui {

// Append-only: a stored choice is the token, not the number.
enum class RecentFileSortKey {
  Recent = 0,    // when it was last opened or saved; newest first
  Name = 1,      // the file name, A to Z (natural order: "img2" before "img10")
  Type = 2,      // the extension, A to Z, then the file name
  FileSize = 3,  // bytes, largest first; a size not known yet sorts last
};

// The token stored in `startPanel/recentFilesSortKey` (a compatibility contract): "recent",
// "name", "type", "size".
[[nodiscard]] QString recent_file_sort_key_token(RecentFileSortKey key);
// The key of a stored token; nullopt for anything else (a newer build's key, a hand edit).
[[nodiscard]] std::optional<RecentFileSortKey> recent_file_sort_key_from_token(const QString& token);

// `newest_first` (the recent list as stored, newest first) in the order of `key`. `reversed`
// turns that order round (Recent reversed is oldest first; Name reversed is Z to A). Entries
// whose keys are equal keep their newest-first order in both directions, so the result never
// depends on the sort's internals. For FileSize, `sizes` holds the sizes known so far, keyed
// by the same path text; an entry without one (a network file, which is never read for this,
// or one the background check has not reached) goes after every known size, newest first,
// in both directions. Name and Type compare without case. Touches no disk.
// The value a cell's badge and a row's right-hand text show for `key` (GitHub issue 793
// follow-up): the rough size for FileSize ("850 B", "1.3 MB", "12 MB": one decimal under 10,
// whole numbers from 10, 1024-based, the number in the system locale and the unit
// translatable), the extension in capitals for Type ("PSD"; nothing for a file without one),
// and nothing for Recent and Name or for a size not known yet (`size` < 0).
[[nodiscard]] QString recent_file_size_badge_text(qint64 bytes);
[[nodiscard]] QString recent_file_badge_text(RecentFileSortKey key, const QString& path, qint64 size);

[[nodiscard]] QStringList sorted_recent_paths(const QStringList& newest_first, RecentFileSortKey key, bool reversed,
                                              const QHash<QString, qint64>& sizes = {});

}  // namespace patchy::ui
