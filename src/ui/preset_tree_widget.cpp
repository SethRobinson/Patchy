#include "ui/preset_tree_widget.hpp"

#include <QDropEvent>
#include <QSignalBlocker>
#include <QTimer>

#include <map>
#include <utility>

namespace patchy::ui {

PresetTreeWidget::PresetTreeWidget(QWidget* parent) : QTreeWidget(parent) {
  setHeaderHidden(true);
  setSelectionMode(QAbstractItemView::ExtendedSelection);
  setIndentation(14);
  connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
    const auto id = item_entry_id(item);
    if (!id.isEmpty()) {
      if (entry_clicked_) {
        entry_clicked_(id);
      }
      return;
    }
    if (item != nullptr && !item->data(0, kFolderMarkerRole).toBool() && special_row_clicked_) {
      special_row_clicked_(item);
    }
  });
  connect(this, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
    const auto id = item_entry_id(item);
    if (!id.isEmpty() && entry_double_clicked_) {
      entry_double_clicked_(id);
    }
  });
}

void PresetTreeWidget::set_entries_callback(std::function<std::vector<PresetTreeEntry>()> callback) {
  entries_ = std::move(callback);
}

void PresetTreeWidget::set_folder_label_callback(
    std::function<QString(const QString&, int)> callback) {
  folder_label_ = std::move(callback);
}

void PresetTreeWidget::set_prepend_rows_callback(std::function<void(QTreeWidget&)> callback) {
  prepend_rows_ = std::move(callback);
}

void PresetTreeWidget::set_entry_row_height(int height) {
  entry_row_height_ = height;
}

void PresetTreeWidget::set_reload_fallback(ReloadFallback fallback) {
  reload_fallback_ = fallback;
}

void PresetTreeWidget::set_folder_state(PresetFolderState* state) {
  folder_state_ = state;
  if (state == nullptr) {
    return;
  }
  connect(state, &PresetFolderState::changed, this, [this] { apply_folder_state(); });
  // Reloads, filters and apply_folder_state block these signals, so what arrives here is the
  // user's: a click on the arrow, a double-click or a key.
  const auto keep = [this](const QTreeWidgetItem* item, bool open) {
    if (folder_state_ != nullptr && filter_text_.isEmpty() && item->data(0, kFolderMarkerRole).toBool()) {
      folder_state_->set_open(item->data(0, Qt::UserRole).toString(), open);
    }
  };
  connect(this, &QTreeWidget::itemExpanded, this, [keep](QTreeWidgetItem* item) { keep(item, true); });
  connect(this, &QTreeWidget::itemCollapsed, this, [keep](QTreeWidgetItem* item) { keep(item, false); });
}

void PresetTreeWidget::set_entry_clicked_callback(std::function<void(const QString&)> callback) {
  entry_clicked_ = std::move(callback);
}

void PresetTreeWidget::set_entry_double_clicked_callback(
    std::function<void(const QString&)> callback) {
  entry_double_clicked_ = std::move(callback);
}

void PresetTreeWidget::set_special_row_clicked_callback(
    std::function<void(QTreeWidgetItem*)> callback) {
  special_row_clicked_ = std::move(callback);
}

void PresetTreeWidget::remember_collapsed_folders() {
  if (!filter_text_.isEmpty()) {
    return;
  }
  collapsed_folders_.clear();
  for (int index = 0; index < topLevelItemCount(); ++index) {
    const auto* item = topLevelItem(index);
    if (item->data(0, kFolderMarkerRole).toBool() && !item->isExpanded()) {
      collapsed_folders_.insert(item->data(0, Qt::UserRole).toString());
    }
  }
}

QStringList PresetTreeWidget::collapsed_folders() const {
  QStringList folders;
  for (int index = 0; index < topLevelItemCount(); ++index) {
    const auto* item = topLevelItem(index);
    if (item->data(0, kFolderMarkerRole).toBool() && !item->isExpanded()) {
      folders.append(item->data(0, Qt::UserRole).toString());
    }
  }
  return folders;
}

QStringList PresetTreeWidget::remembered_collapsed_folders() const {
  return QStringList(collapsed_folders_.begin(), collapsed_folders_.end());
}

void PresetTreeWidget::set_collapsed_folders(const QStringList& folders) {
  collapsed_folders_ = QSet<QString>(folders.begin(), folders.end());
}

bool PresetTreeWidget::folder_starts_open(const QString& folder) const {
  return folder_state_ != nullptr ? folder_state_->is_open(folder) : !collapsed_folders_.contains(folder);
}

void PresetTreeWidget::apply_folder_state() {
  if (!filter_text_.isEmpty()) {
    return;
  }
  const QSignalBlocker blocker(this);
  for (int index = 0; index < topLevelItemCount(); ++index) {
    auto* item = topLevelItem(index);
    if (item->data(0, kFolderMarkerRole).toBool()) {
      item->setExpanded(folder_starts_open(item->data(0, Qt::UserRole).toString()));
    }
  }
}

QStringList PresetTreeWidget::folders() const {
  QStringList names;
  for (int index = 0; index < topLevelItemCount(); ++index) {
    const auto* item = topLevelItem(index);
    if (item->data(0, kFolderMarkerRole).toBool()) {
      names.append(item->data(0, Qt::UserRole).toString());
    }
  }
  return names;
}

void PresetTreeWidget::set_all_folders_expanded(bool expanded) {
  if (folder_state_ != nullptr && filter_text_.isEmpty()) {
    if (expanded) {
      folder_state_->open_all(folders());
    } else {
      folder_state_->close_all();
    }
    return;
  }
  const QSignalBlocker blocker(this);
  for (int index = 0; index < topLevelItemCount(); ++index) {
    auto* item = topLevelItem(index);
    if (item->data(0, kFolderMarkerRole).toBool()) {
      item->setExpanded(expanded);
    }
  }
}

QTreeWidgetItem* PresetTreeWidget::folder_row(const QString& folder) const {
  for (int index = 0; index < topLevelItemCount(); ++index) {
    auto* item = topLevelItem(index);
    if (!folder.isEmpty() && item->data(0, kFolderMarkerRole).toBool() &&
        item->data(0, Qt::UserRole).toString() == folder) {
      return item;
    }
  }
  return nullptr;
}

void PresetTreeWidget::select_folder(const QString& folder) {
  if (auto* item = folder_row(folder); item != nullptr && !item->isHidden()) {
    setCurrentItem(item);
    scrollTo(indexFromItem(item));
  }
}

void PresetTreeWidget::set_filter_text(const QString& text) {
  const auto needle = text.trimmed();
  const auto selected_before = selected_ids();
  if (filter_text_.isEmpty() && !needle.isEmpty()) {
    remember_collapsed_folders();
  }
  filter_text_ = needle;
  apply_filter();
  if (selected_ids() != selected_before) {
    emit itemSelectionChanged();
  }
}

void PresetTreeWidget::apply_filter() {
  const QSignalBlocker blocker(this);
  const auto& needle = filter_text_;
  const auto matches = [&needle](const QTreeWidgetItem* item) {
    return needle.isEmpty() || item->text(0).contains(needle, Qt::CaseInsensitive);
  };
  for (int index = 0; index < topLevelItemCount(); ++index) {
    auto* item = topLevelItem(index);
    if (!item->data(0, kFolderMarkerRole).toBool()) {
      item->setHidden(!matches(item));
      continue;
    }
    int visible = 0;
    for (int child = 0; child < item->childCount(); ++child) {
      const bool show = matches(item->child(child));
      item->child(child)->setHidden(!show);
      visible += show ? 1 : 0;
    }
    item->setHidden(visible == 0);
    item->setExpanded(!needle.isEmpty() || folder_starts_open(item->data(0, Qt::UserRole).toString()));
  }
}

QTreeWidgetItem* PresetTreeWidget::first_visible_entry() const {
  for (int index = 0; index < topLevelItemCount(); ++index) {
    auto* item = topLevelItem(index);
    if (item->isHidden()) {
      continue;
    }
    if (!item->data(0, kFolderMarkerRole).toBool()) {
      if (!item_entry_id(item).isEmpty()) {
        return item;
      }
      continue;
    }
    for (int child = 0; child < item->childCount(); ++child) {
      if (!item->child(child)->isHidden()) {
        return item->child(child);
      }
    }
  }
  return nullptr;
}

QString PresetTreeWidget::first_visible_entry_id() const {
  return item_entry_id(first_visible_entry());
}

void PresetTreeWidget::focus_from_filter() {
  auto* first = first_visible_entry();
  if (first == nullptr) {
    return;
  }
  if (selected_ids().isEmpty()) {
    // Without a filter the first entry may sit in a closed folder: its folder's row then.
    setCurrentItem(first->parent() != nullptr && !first->parent()->isExpanded() ? first->parent() : first);
  }
  setFocus(Qt::TabFocusReason);
}

void PresetTreeWidget::set_drop_callback(std::function<void(const QStringList&, const QString&)> moved) {
  drop_moved_ = std::move(moved);
  const bool enabled = static_cast<bool>(drop_moved_);
  setDragEnabled(enabled);
  setAcceptDrops(enabled);
  setDropIndicatorShown(enabled);
  setDragDropMode(enabled ? QAbstractItemView::InternalMove : QAbstractItemView::NoDragDrop);
}

void PresetTreeWidget::dragEnterEvent(QDragEnterEvent* event) {
  if (drop_moved_ && event->source() == this) {
    event->acceptProposedAction();
    return;
  }
  event->ignore();
}

void PresetTreeWidget::dragMoveEvent(QDragMoveEvent* event) {
  if (drop_moved_ && event->source() == this) {
    event->acceptProposedAction();
    return;
  }
  event->ignore();
}

void PresetTreeWidget::dropEvent(QDropEvent* event) {
  if (!drop_moved_ || event->source() != this) {
    event->ignore();
    return;
  }
  // The library owns the order (folder, then name), so the rows never move themselves:
  // only the folder changes, and the callback reloads the tree.
  event->setDropAction(Qt::IgnoreAction);
  event->accept();
  drop_selected_on(itemAt(event->position().toPoint()));
}

void PresetTreeWidget::drop_selected_on(const QTreeWidgetItem* target) {
  QString folder;
  if (target != nullptr) {
    if (target->data(0, kFolderMarkerRole).toBool()) {
      folder = target->data(0, Qt::UserRole).toString();
    } else if (target->parent() != nullptr) {
      folder = target->parent()->data(0, Qt::UserRole).toString();
    }
  }
  const auto ids = selected_ids();
  if (ids.isEmpty() || !drop_moved_) {
    return;
  }
  QTimer::singleShot(0, this, [this, ids, folder] {
    if (drop_moved_) {
      drop_moved_(ids, folder);
    }
  });
}

void PresetTreeWidget::reload(const QString& select_id) {
  rebuild(select_id, true);
}

void PresetTreeWidget::refresh() {
  const auto folder = current_folder();
  rebuild(current_id(), false);
  if (!folder.isEmpty()) {
    const QSignalBlocker blocker(this);
    select_folder(folder);
  }
}

void PresetTreeWidget::rebuild(const QString& select_id, bool open_selected_folder) {
  const QSignalBlocker blocker(this);
  clear();
  if (!entries_) {
    return;
  }
  QTreeWidgetItem* select_item = nullptr;
  if (prepend_rows_) {
    prepend_rows_(*this);
  }
  std::map<QString, QTreeWidgetItem*> folder_items;
  for (const auto& entry : entries_()) {
    QTreeWidgetItem* parent_item = nullptr;
    if (!entry.folder.isEmpty()) {
      auto found = folder_items.find(entry.folder);
      if (found == folder_items.end()) {
        auto* folder_item = new QTreeWidgetItem(this);
        folder_item->setData(0, kFolderMarkerRole, true);
        folder_item->setData(0, Qt::UserRole, entry.folder);
        auto font = folder_item->font(0);
        font.setBold(true);
        folder_item->setFont(0, font);
        found = folder_items.emplace(entry.folder, folder_item).first;
      }
      parent_item = found->second;
    }
    auto* item = parent_item != nullptr ? new QTreeWidgetItem(parent_item)
                                        : new QTreeWidgetItem(this);
    item->setText(0, entry.text);
    item->setIcon(0, entry.icon);
    item->setSizeHint(0, QSize(0, entry_row_height_));
    item->setData(0, Qt::UserRole, entry.id);
    item->setToolTip(0, entry.tool_tip);
    if (entry.id == select_id) {
      select_item = item;
    }
  }
  for (const auto& [folder, item] : folder_items) {
    item->setText(0, folder_label_ ? folder_label_(folder, item->childCount()) : folder);
  }
  const bool filtering = !filter_text_.isEmpty();
  auto* select_folder_item = select_item != nullptr ? select_item->parent() : nullptr;
  if (select_folder_item != nullptr && open_selected_folder && !filtering && folder_state_ != nullptr) {
    folder_state_->show_folder(select_folder_item->data(0, Qt::UserRole).toString());
  }
  apply_filter();
  if (select_item != nullptr) {
    if (select_folder_item != nullptr && open_selected_folder) {
      select_folder_item->setExpanded(true);
    }
    // One the filter hides is current all the same: it shows again when the filter ends, and
    // selected_ids() leaves it out until then.
    setCurrentItem(select_item);
    if (!select_item->isHidden()) {
      scrollTo(indexFromItem(select_item));
    }
    return;
  }
  if (reload_fallback_ == ReloadFallback::none || topLevelItemCount() == 0) {
    return;
  }
  if (filtering) {
    if (auto* first_match = first_visible_entry(); first_match != nullptr) {
      setCurrentItem(first_match);
    }
    return;
  }
  auto* first = topLevelItem(0);
  const auto folder_with_children =
      first->data(0, kFolderMarkerRole).toBool() && first->childCount() > 0;
  if (reload_fallback_ == ReloadFallback::first_entry_expanding && folder_with_children) {
    first->setExpanded(true);
    setCurrentItem(first->child(0));
  } else if (reload_fallback_ == ReloadFallback::first_entry_when_expanded &&
             folder_with_children && first->isExpanded()) {
    setCurrentItem(first->child(0));
  } else {
    setCurrentItem(first);
  }
}

void PresetTreeWidget::scrollTo(const QModelIndex& index, ScrollHint hint) {
  if (folder_state_ != nullptr && index.parent().isValid() && !isExpanded(index.parent())) {
    return;
  }
  QTreeWidget::scrollTo(index, hint);
}

QString PresetTreeWidget::current_id() const {
  return item_entry_id(currentItem());
}

QString PresetTreeWidget::current_folder() const {
  const auto* item = currentItem();
  return item != nullptr && item->data(0, kFolderMarkerRole).toBool() ? item->data(0, Qt::UserRole).toString()
                                                                       : QString();
}

QStringList PresetTreeWidget::selected_ids() const {
  QStringList ids;
  const auto add_unique = [&ids](const QString& id) {
    if (!id.isEmpty() && !ids.contains(id)) {
      ids.append(id);
    }
  };
  // Only the filter hides rows; an entry in a closed folder is not hidden.
  for (const auto* item : selectedItems()) {
    if (item->data(0, kFolderMarkerRole).toBool()) {
      for (int child = 0; child < item->childCount(); ++child) {
        if (!item->child(child)->isHidden()) {
          add_unique(item_entry_id(item->child(child)));
        }
      }
    } else if (!item->isHidden()) {
      add_unique(item_entry_id(item));
    }
  }
  return ids;
}

QString PresetTreeWidget::item_entry_id(const QTreeWidgetItem* item) {
  return item != nullptr && !item->data(0, kFolderMarkerRole).toBool()
             ? item->data(0, Qt::UserRole).toString()
             : QString();
}

}  // namespace patchy::ui
