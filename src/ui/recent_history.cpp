#include "ui/recent_history.hpp"

#include "ui/app_settings.hpp"

#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QSettings>
#include <QtLogging>

#include <memory>

namespace patchy::ui {

namespace {

QString files_key() { return QStringLiteral("recentFiles"); }
QString folders_key() { return QStringLiteral("recentFolders"); }
QString remember_key() { return QStringLiteral("rememberRecentFiles"); }

bool remembers(const QSettings& settings) { return settings.value(remember_key(), true).toBool(); }

bool has_lists(const QSettings& settings) { return settings.contains(files_key()) || settings.contains(folders_key()); }

void remove_lists(QSettings& settings) {
  settings.remove(files_key());
  settings.remove(folders_key());
}

// QSettings merges different keys, but a recent list is one value. Serialize the
// complete read/modify/write so simultaneous GUI, headless and MCP saves cannot
// replace each other's entries. Use a separate lock from QSettings' own .lock.
// False when another process held the lock all along.
bool lock_history(const QSettings& settings, std::unique_ptr<QLockFile>& lock) {
  if (settings.format() != QSettings::IniFormat) {
    return true;
  }
  QDir().mkpath(QFileInfo(settings.fileName()).absolutePath());
  lock = std::make_unique<QLockFile>(settings.fileName() + QStringLiteral(".recent-lock"));
  if (lock->tryLock(1000)) {
    return true;
  }
  qWarning("Could not lock recent history for update");
  return false;
}

}  // namespace

bool stored_remember_recent_files() {
  auto settings = recent_history_settings();
  settings.sync();
  return remembers(settings);
}

bool set_stored_remember_recent_files(bool remember) {
  auto settings = recent_history_settings();
  // Written even without the lock: a list another writer then puts back is hidden while the
  // option is off, and the next read deletes it (stored_recent_history).
  std::unique_ptr<QLockFile> lock;
  lock_history(settings, lock);
  settings.sync();
  if (remembers(settings) == remember) {
    return false;
  }
  if (remember) {
    settings.remove(remember_key());
  } else {
    settings.setValue(remember_key(), false);
  }
  remove_lists(settings);
  settings.sync();
  return true;
}

QStringList stored_recent_history(const QString& key) {
  auto settings = recent_history_settings();
  settings.sync();
  if (remembers(settings)) {
    return settings.value(key).toStringList();
  }
  if (has_lists(settings)) {
    std::unique_ptr<QLockFile> lock;
    if (lock_history(settings, lock)) {
      settings.sync();
      if (!remembers(settings)) {  // still off now that nobody else is writing
        remove_lists(settings);
        settings.sync();
      }
    }
  }
  return {};
}

QStringList update_recent_history(const QString& key, int limit, const std::function<void(QStringList&)>& update) {
  auto settings = recent_history_settings();
  std::unique_ptr<QLockFile> lock;
  const bool locked = lock_history(settings, lock);
  settings.sync();
  if (!remembers(settings)) {
    return {};
  }
  auto paths = settings.value(key).toStringList();
  if (!locked) {
    return paths;
  }
  while (paths.size() > limit) paths.removeLast();
  update(paths);
  paths.removeDuplicates();
  while (paths.size() > limit) paths.removeLast();
  settings.setValue(key, paths);
  settings.sync();
  return paths;
}

}  // namespace patchy::ui
