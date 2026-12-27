#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

namespace patchy::ui {

// Which folders of a preset list are open, for lists whose folders start closed (the style
// lists, GitHub issue 888). PresetTreeWidget and PresetGridWidget take one through
// set_folder_state; the views that share it always show the same folders open.
//
// The folders the user opens are kept in settings under the key as they change, by stored
// folder name, so a folder nobody has opened is closed. A folder Patchy opens by itself to
// show an entry in it (an import, a duplicate) is not kept: it closes when the next one opens
// this way or this object goes away, so a run of imports never leaves a long list of open
// folders behind.
class PresetFolderState : public QObject {
  Q_OBJECT

public:
  explicit PresetFolderState(QString settings_key, QObject* parent = nullptr);

  [[nodiscard]] bool is_open(const QString& folder) const;

  // The user opened or closed one folder, or all of them. Kept.
  void set_open(const QString& folder, bool open);
  void open_all(const QStringList& folders);
  void close_all();
  // A renamed folder stays as open as it was.
  void rename_folder(const QString& from, const QString& to);

  // Opens a folder to show an entry in it. Not kept.
  void show_folder(const QString& folder);

signals:
  void changed();

private:
  // Settings are read again before every change, so another window's changes survive.
  void load();
  void save();

  QString settings_key_;
  QStringList kept_open_;
  QString shown_folder_;
};

}  // namespace patchy::ui
