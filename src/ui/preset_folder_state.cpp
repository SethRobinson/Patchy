#include "ui/preset_folder_state.hpp"

#include "ui/app_settings.hpp"

#include <utility>

namespace patchy::ui {

PresetFolderState::PresetFolderState(QString settings_key, QObject* parent)
    : QObject(parent), settings_key_(std::move(settings_key)) {
  load();
}

bool PresetFolderState::is_open(const QString& folder) const {
  return kept_open_.contains(folder) || (!shown_folder_.isEmpty() && shown_folder_ == folder);
}

void PresetFolderState::set_open(const QString& folder, bool open) {
  if (folder.isEmpty()) {
    return;
  }
  load();
  if (shown_folder_ == folder) {
    shown_folder_.clear();
  }
  if (!open) {
    kept_open_.removeAll(folder);
  } else if (!kept_open_.contains(folder)) {
    kept_open_.append(folder);
  }
  save();
  emit changed();
}

void PresetFolderState::open_all(const QStringList& folders) {
  load();
  shown_folder_.clear();
  for (const auto& folder : folders) {
    if (!folder.isEmpty() && !kept_open_.contains(folder)) {
      kept_open_.append(folder);
    }
  }
  save();
  emit changed();
}

void PresetFolderState::close_all() {
  shown_folder_.clear();
  kept_open_.clear();
  save();
  emit changed();
}

void PresetFolderState::rename_folder(const QString& from, const QString& to) {
  if (from.isEmpty() || from == to) {
    return;
  }
  load();
  if (shown_folder_ == from) {
    shown_folder_ = to;
  }
  if (kept_open_.removeAll(from) > 0) {
    if (!to.isEmpty() && !kept_open_.contains(to)) {
      kept_open_.append(to);
    }
    save();
  }
  emit changed();
}

void PresetFolderState::show_folder(const QString& folder) {
  if (folder.isEmpty() || is_open(folder)) {
    return;
  }
  shown_folder_ = folder;
  emit changed();
}

void PresetFolderState::load() {
  kept_open_ = app_settings().value(settings_key_).toStringList();
}

void PresetFolderState::save() {
  auto settings = app_settings();
  if (kept_open_.isEmpty()) {
    settings.remove(settings_key_);
  } else {
    settings.setValue(settings_key_, kept_open_);
  }
}

}  // namespace patchy::ui
