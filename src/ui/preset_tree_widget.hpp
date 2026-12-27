#pragma once

#include "ui/preset_folder_state.hpp"

#include <QIcon>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTreeWidget>

class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;

#include <functional>
#include <vector>

namespace patchy::ui {

// One entry row for PresetTreeWidget::reload. The id lands in Qt::UserRole
// (UI tests read it there); a non-empty folder groups the entry under a bold
// folder row keyed by the folder name.
struct PresetTreeEntry {
  QString id;
  QString text;
  QIcon icon;
  QString tool_tip;
  QString folder;
};

// Folder-grouped preset tree shared by the preset manager dialogs and
// StyleBrowserWidget: entry rows under bold single-level folder rows with
// per-folder counts, collapse preservation across reloads, selection helpers
// (a selected folder row stands for all of its children), and reload
// preserving the selected id. Deliberately not a Q_OBJECT: configuration and
// click dispatch use std::function callbacks so each user keeps its strings
// (and therefore its translation context) and its own signals local.
class PresetTreeWidget : public QTreeWidget {
public:
  static constexpr int kFolderMarkerRole = Qt::UserRole + 1;

  // What reload selects when select_id is absent from the rebuilt tree.
  enum class ReloadFallback {
    none,                       // leave nothing selected
    first_entry_expanding,      // first row; a leading folder is expanded and its first child selected
    first_entry_when_expanded,  // first row; descend into a folder only if it is already expanded
  };

  explicit PresetTreeWidget(QWidget* parent = nullptr);

  void set_entries_callback(std::function<std::vector<PresetTreeEntry>()> callback);
  // Formats the "<folder> (<count>)" label; the callback owns the translated string.
  void set_folder_label_callback(std::function<QString(const QString& folder, int count)> callback);
  // Inserts special leading rows (e.g. the Styles page's "No Style" row) before the entries.
  void set_prepend_rows_callback(std::function<void(QTreeWidget& tree)> callback);
  void set_entry_row_height(int height);
  void set_reload_fallback(ReloadFallback fallback);
  // Folders start closed and open as `state` says, instead of starting open and closing as the
  // remembered set below says. What the user opens or closes goes to the state, and views that
  // share one follow each other. The state must outlive this widget's use of it.
  void set_folder_state(PresetFolderState* state);
  void set_entry_clicked_callback(std::function<void(const QString& id)> callback);
  void set_entry_double_clicked_callback(std::function<void(const QString& id)> callback);
  // Clicks on prepended special rows (rows that are neither folders nor entries).
  void set_special_row_clicked_callback(std::function<void(QTreeWidgetItem* item)> callback);

  // The manager dialogs call this before mutating their libraries. Does nothing while a filter
  // narrows the list: the filter opens folders itself, and the set recorded when it started stands.
  void remember_collapsed_folders();
  // The collapsed folder rows as the tree shows them now, and the set a reload starts from
  // (the Custom Shape picker keeps it in settings).
  [[nodiscard]] QStringList collapsed_folders() const;
  // The set the last remember_collapsed_folders() (or a filter starting) recorded.
  [[nodiscard]] QStringList remembered_collapsed_folders() const;
  void set_collapsed_folders(const QStringList& folders);
  // Rebuilds the rows, makes `select_id` current and opens its folder. An active filter stays on.
  void reload(const QString& select_id = {});
  // Rebuilds the rows and keeps the current one, leaving every folder as it is.
  void refresh();

  // Collapse All and Expand All. With a folder state this is the user's choice and is kept;
  // while a filter narrows the list it only changes what shows now.
  void set_all_folders_expanded(bool expanded);
  [[nodiscard]] QStringList folders() const;
  // Makes a folder row current; does nothing when there is none (or a filter hides it).
  void select_folder(const QString& folder);

  // Shows only the entries whose text contains `text` (case-insensitive), with their folders
  // expanded; an empty text shows everything again with the folders as they were. Emits
  // itemSelectionChanged when that changes selected_ids().
  void set_filter_text(const QString& text);
  // The first entry row the filter leaves visible, in tree order; empty when none.
  [[nodiscard]] QString first_visible_entry_id() const;
  // Focuses the list from its filter field (Enter or Down there): the first entry the filter
  // shows becomes current when none it shows is selected. Does nothing when it shows none.
  void focus_from_filter();

  // Turns on dragging entries onto folder rows: `moved` gets the selected entry ids and the
  // target folder (a folder row, an entry's folder, or empty for the space below the rows,
  // which ungroups them). Called after the drop returns, so it may reload the tree.
  void set_drop_callback(std::function<void(const QStringList& ids, const QString& folder)> moved);
  // What a drop of the selected rows onto `target` does (null: the space below the rows);
  // dropEvent's whole effect, public so tests can drive it without a drag.
  void drop_selected_on(const QTreeWidgetItem* target);

  // Entry id of the current row; empty for folder and special rows.
  [[nodiscard]] QString current_id() const;
  // Folder of the current row when it is a folder row; empty otherwise.
  [[nodiscard]] QString current_folder() const;
  // Selected entry ids with folder rows expanded to their children, deduped,
  // in tree order. Entries the filter hides are left out, so an action on the
  // selection never reaches a row the user cannot see.
  [[nodiscard]] QStringList selected_ids() const;
  [[nodiscard]] static QString item_entry_id(const QTreeWidgetItem* item);

  // Qt opens the closed folder of any entry it scrolls to, even one that only becomes current
  // or is current when the view shows; with a folder state that would pass for the user's choice.
  // QTreeWidget::scrollToItem() skips this override: call scrollTo(indexFromItem(item)) instead.
  void scrollTo(const QModelIndex& index, ScrollHint hint = EnsureVisible) override;

protected:
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dropEvent(QDropEvent* event) override;

private:
  void rebuild(const QString& select_id, bool open_selected_folder);
  void apply_filter();
  void apply_folder_state();
  [[nodiscard]] bool folder_starts_open(const QString& folder) const;
  [[nodiscard]] QTreeWidgetItem* folder_row(const QString& folder) const;
  [[nodiscard]] QTreeWidgetItem* first_visible_entry() const;

  std::function<void(const QStringList&, const QString&)> drop_moved_;
  QPointer<PresetFolderState> folder_state_;
  QString filter_text_;
  std::function<std::vector<PresetTreeEntry>()> entries_;
  std::function<QString(const QString&, int)> folder_label_;
  std::function<void(QTreeWidget&)> prepend_rows_;
  std::function<void(const QString&)> entry_clicked_;
  std::function<void(const QString&)> entry_double_clicked_;
  std::function<void(QTreeWidgetItem*)> special_row_clicked_;
  QSet<QString> collapsed_folders_;
  int entry_row_height_{46};
  ReloadFallback reload_fallback_{ReloadFallback::none};
};

}  // namespace patchy::ui
