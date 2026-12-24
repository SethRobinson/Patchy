#pragma once

// The stored recent files and folders, and the option that turns them off
// (docs/ui-conventions-menus-recent-list.md, "Turning recent files off"). Everything lives in
// recent_history_settings(), which the MCP connector and other isolated runs share with the
// user's Patchy, so the option reaches them too: every write goes through
// update_recent_history, which records nothing while it is off.

#include <QString>
#include <QStringList>

#include <functional>

namespace patchy::ui {

// Preferences > Application > Remember recent files and folders (GitHub issue 877). On by
// default. Stored as `rememberRecentFiles` beside the lists (a compatibility contract), as
// false only; on is no key. The read syncs with the file first: another Patchy may have
// changed it.
[[nodiscard]] bool stored_remember_recent_files();
// Stores the choice and deletes both stored lists, so off leaves no paths behind and on starts
// empty. A choice that is already stored changes nothing. Returns whether it changed.
bool set_stored_remember_recent_files(bool remember);

// The stored list under `key` (`recentFiles` or `recentFolders`), newest first; no entry is
// looked at on disk. Empty while the option is off, and a list found then (an older Patchy
// does not know the option) is deleted.
[[nodiscard]] QStringList stored_recent_history(const QString& key);

// Reads, changes and writes one list as a single locked step, against the latest stored list,
// and returns what is stored now. While the option is off `update` never runs and nothing is
// recorded.
QStringList update_recent_history(const QString& key, int limit, const std::function<void(QStringList&)>& update);

}  // namespace patchy::ui
