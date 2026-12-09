#pragma once

#include <QHash>
#include <QStringList>
#include <QWidget>

#include "ui/recent_file_sort.hpp"

#include <functional>
#include <vector>

class QBoxLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace patchy::ui {

class RecentFileList;
class RecentThumbnailCache;

// The empty-workspace start panel: shown (as an overlay filling the document tab
// area) whenever no document sessions exist. Offers New, Clipboard and Open buttons
// and the clickable recent files, as a list or as a grid of thumbnails in a section
// that grows with the window, and carries
// the app branding (artwork, title, version, tagline, credit and links in the header)
// plus the startup update-check status at the bottom; MainWindow owns visibility and
// geometry.
class StartPanel final : public QWidget {
  Q_OBJECT

 public:
  explicit StartPanel(QWidget* parent = nullptr);

  // Replaces the recent list with the first files from paths (capped; the caller
  // has already dropped missing ones, and this never touches the disk). The
  // whole Recent section hides when the list is empty. The typed name filter,
  // if any, is reapplied to the new list. A list equal to the one shown changes
  // nothing (rows, hover and scroll position stay), so MainWindow pushes freely,
  // whether or not the panel is showing.
  void set_recent_files(const QStringList& paths);

  // The files open in the window now (a PDF in its viewer, while the Home Screen shows):
  // their rows and cells get the "open" marker (GitHub issue 787). Repaints only on a change.
  void set_open_files(const QStringList& paths);

  // The window just recorded an open or save: clears the filter and scrolls the
  // list to its top, so that file is the first row in view.
  void show_newest_recent_file();

  // Footer update-check line; an empty text hides it. MainWindow pushes the
  // startup check result here even while the panel is hidden, so the cached
  // status shows if the panel reappears later.
  void set_update_status(const QString& text);

  // Enables the Clipboard button; MainWindow mirrors File > Open from Clipboard's
  // enabled state here (an image on the clipboard). Always off in the browser build.
  void set_clipboard_available(bool available);

  // Recent Files as a grid of thumbnails or as the list (GitHub issue 750). The two buttons
  // beside the filter switch it; the choice is stored (`startPanel/recentFilesGridView`,
  // app_settings.hpp) and the grid is the default. Choosing the list keeps the cached
  // thumbnails while Patchy runs, so going back to the grid shows them at once; MainWindow
  // deletes them when it quits with the list still chosen, unless Preferences keeps them
  // (stored_start_panel_keep_thumbnails_in_list_view). The browser build keeps no recent
  // files, so it has the list only and no buttons.
  [[nodiscard]] bool recent_grid_view() const noexcept { return recent_grid_view_; }
  void set_recent_grid_view(bool grid);
  // The pictures behind the grid. MainWindow gives it the composite of a document it just
  // opened or saved and tells it which entries left the stored recent list.
  [[nodiscard]] RecentThumbnailCache& recent_thumbnails() { return *recent_thumbnails_; }
  // The order the recent files are shown in (GitHub issue 793): the Sort menu's key and the
  // direction button beside it. Stored (app_settings.hpp, recent_file_sort.hpp) and applied to
  // the list and the grid alike; the Open Recent menus stay newest first. set_recent_sort is
  // what the menu and the button call; it stores the choice and refills the rows.
  [[nodiscard]] RecentFileSortKey recent_sort_key() const noexcept { return recent_sort_key_; }
  [[nodiscard]] bool recent_sort_reversed() const noexcept { return recent_sort_reversed_; }
  void set_recent_sort(RecentFileSortKey key, bool reversed);
  // The recent files in the order the rows show them, the filter aside.
  [[nodiscard]] QStringList recent_paths_in_order() const;
  // File sizes, by path, from MainWindow's background check of the recent list (local files
  // only; nothing here reads the disk). With File size chosen, a change that moves an entry
  // refills the rows; the keyboard stays on its file.
  void set_recent_file_sizes(const QHash<QString, qint64>& sizes);
  // Whether the Sort menu and the direction button sit in the Recent Files header beside the
  // filter (false: a line of their own under it, in a narrow panel).
  [[nodiscard]] bool sort_beside_filter() const noexcept { return sort_beside_filter_; }
  // Preferences changed whether recent files on network locations are read for their pictures:
  // every cell gets another look under the new rule.
  void set_network_thumbnails_enabled(bool enabled);
  // New, Clipboard and Open stand in a column beside the header while the panel has the room
  // for both side by side, else in a row under the header (GitHub issue 750 follow-up).
  [[nodiscard]] bool buttons_beside_header() const noexcept { return buttons_beside_header_; }
  // The narrowest the panel can be with nothing cut: the New, Clipboard and Open row, the
  // Recent Files header (its filter at its minimum, List and Grid) and the header with its
  // title and tagline wrapped, each with the panel's margins; and the height that block and
  // one row of recent files need at that width. MainWindow makes it the tab area's minimum
  // while the Home Screen shows (it scales with the text size and the language).
  QSize minimumSizeHint() const override;

 signals:
  void new_document_requested();
  void open_clipboard_requested();
  void open_requested();
  void recent_file_requested(const QString& path);
  // Right-click on a recent row; MainWindow builds the menu so it shares the
  // Open Recent menu's actions, reveal helper, and status messages.
  void recent_file_context_menu_requested(const QString& path, const QPoint& global_position);
  // The remove (x) button on a hovered recent row (GitHub issue 157).
  void recent_file_remove_requested(const QString& path);
  // The Clear button beside the Recent Files heading; MainWindow asks before it clears.
  void clear_recent_files_requested();
  // The user switched between the list and the grid.
  void recent_grid_view_changed(bool grid);
  // File size was chosen: the sizes are worth a fresh background check now.
  void recent_file_sizes_wanted();
  // minimumSizeHint() changed (a language, the text size, the recent files appearing).
  void minimum_size_changed();

 protected:
  void showEvent(QShowEvent* event) override;
  void changeEvent(QEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  // Tab and Shift+Tab cycle through the panel's own controls.
  bool focusNextPrevChild(bool next) override;
  // The stylesheet background, then a theme package's backdrop image when the
  // active theme has one (the empty workspace is pasteboard, theme_backdrop.hpp).
  void paintEvent(QPaintEvent* event) override;

 private:
  // Rebuilds the visible rows from recent_paths_ through the current filter text.
  void rebuild_recent_rows();
  // Opens the topmost row that is a real file; the no-match placeholder is skipped.
  void open_first_recent_match();
  // Puts the list widget and the two view buttons in step with recent_grid_view_.
  void apply_recent_view();
  // Sets how wide the Recent Files section may grow: by view, and in the grid by how many
  // entries there are to fill a row.
  void update_recent_section_width();
  // Keeps Clear, Sort, its direction, List and Grid as wide as their text in a narrow panel.
  void pin_recent_header_buttons();
  // The Sort button's text, the menu's check mark and the direction button's arrow and tooltip.
  void update_recent_sort_controls();
  // Gives each row the value the chosen order is by (kRecentBadgeRole): a size, an extension, or
  // nothing. Only rows whose value changed are touched, so only their cells repaint.
  void update_recent_badges();
  // Puts the Sort pair beside the filter while the header holds it, else on a line under it.
  void place_recent_sort_controls();
  // The Recent Files header's narrowest width without the Sort pair in it.
  [[nodiscard]] int recent_header_minimum_without_sort() const;
  // Puts the buttons beside the header or under it, by the panel's width.
  void update_buttons_placement();
  [[nodiscard]] bool buttons_fit_beside_header() const;
  [[nodiscard]] int buttons_column_width() const;
  // Emits minimum_size_changed when minimumSizeHint() differs from the last one.
  void refresh_minimum_size();
  [[nodiscard]] int required_width() const;

  // Every existing recent file, filter or no filter; the list widget holds only
  // the rows the filter currently keeps.
  std::vector<std::function<void()>> retranslation_callbacks_;
  QStringList recent_paths_;
  QLabel* recent_label_{nullptr};
  QLineEdit* recent_filter_edit_{nullptr};
  QWidget* recent_section_{nullptr};
  RecentFileList* recent_list_{nullptr};
  QToolButton* recent_clear_button_{nullptr};
  QToolButton* recent_list_view_button_{nullptr};
  QToolButton* recent_grid_view_button_{nullptr};
  // The Sort button and its direction button: a layout of the section's, moved between the
  // header and recent_sort_line_.
  QHBoxLayout* recent_sort_pair_{nullptr};
  QToolButton* recent_sort_button_{nullptr};
  QMenu* recent_sort_menu_{nullptr};
  QToolButton* recent_sort_direction_button_{nullptr};
  // The line under the header that holds the Sort pair in a narrow panel (empty otherwise).
  QHBoxLayout* recent_sort_line_{nullptr};
  RecentFileSortKey recent_sort_key_{RecentFileSortKey::Recent};
  bool recent_sort_reversed_{false};
  bool sort_beside_filter_{true};
  QHash<QString, qint64> recent_file_sizes_;
  // recent_paths_ in the chosen order (what the rows were last filled from).
  QStringList recent_paths_in_order_;
  RecentThumbnailCache* recent_thumbnails_{nullptr};
  bool recent_grid_view_{false};
  QLabel* update_status_label_{nullptr};
  // The layout at the bottom of the panel that holds the status line (see the constructor).
  QVBoxLayout* update_status_area_{nullptr};
  QPushButton* clipboard_button_{nullptr};
  QWidget* column_{nullptr};
  QVBoxLayout* column_layout_{nullptr};
  QHBoxLayout* header_row_{nullptr};
  QVBoxLayout* header_text_{nullptr};
  QWidget* buttons_{nullptr};
  QBoxLayout* buttons_layout_{nullptr};
  bool buttons_beside_header_{false};
  QHBoxLayout* recent_header_{nullptr};
  QSize last_minimum_size_;
};

}  // namespace patchy::ui
