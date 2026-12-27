#pragma once

#include "ui/preset_tree_widget.hpp"

#include <QPoint>
#include <QString>
#include <QStringList>

namespace patchy::ui {

class StyleLibrary;

// Folder-tree style browser shared by the Layer Style dialog's Styles page and
// the Style Manager: bold folder rows with counts, entry rows with rendered
// thumbnails, folders that start closed and open as the PresetFolderState says,
// and a context menu with Collapse All, Expand All and "Export to .asl..." for
// the selection (a folder row exports its contents; the default filename comes
// from the folder). The widget refreshes itself on StyleLibrary::changed(). A
// thin adapter over PresetTreeWidget: the tree mechanics live there, the style
// strings/signals/context menu here.
class StyleBrowserWidget : public PresetTreeWidget {
  Q_OBJECT

public:
  // `folders` is shared by every style list open at once and must outlive them.
  StyleBrowserWidget(StyleLibrary* library, PresetFolderState* folders, QWidget* parent = nullptr);

  void set_icon_extent(int extent);
  // Shows a "No Style" first row (the dialog page's clear-all-effects entry).
  void set_show_no_style_entry(bool show);

  // Storage id of the current row; empty for folder rows and No Style.
  [[nodiscard]] QString current_storage_id() const;
  [[nodiscard]] bool current_is_no_style() const;
  // Selected entries with folder rows expanded to their children, deduped, in
  // tree order.
  [[nodiscard]] QStringList selected_storage_ids() const;

  // The context menu's "Export to .asl..." body: file prompt + export_selection_to.
  void export_selection();
  // The prompt-free half (public so offscreen tests can drive the selection
  // expansion + export without a modal file dialog).
  bool export_selection_to(const QString& path);
  // The context menu (the Styles grid shares it with this list): the export of
  // `ids` when there are any, then Collapse All and Expand All. `folder` names
  // the folder row it was opened on, empty for a style or empty space.
  void exec_context_menu(const QPoint& global_position, const QStringList& ids, const QString& folder);

signals:
  // A style row was clicked/activated (the Styles page applies on click).
  void style_clicked(const QString& storage_id);
  void style_double_clicked(const QString& storage_id);
  void no_style_clicked();

private:
  void show_context_menu(const QPoint& position);
  [[nodiscard]] QString export_suggested_name() const;
  bool export_ids_to(const QStringList& ids, const QString& path);
  void export_ids(const QStringList& ids, const QString& suggested_name);

  StyleLibrary* library_{nullptr};
  int icon_extent_{48};
  bool show_no_style_entry_{false};
};

}  // namespace patchy::ui
