#include "ui/hotkey_registry.hpp"

#include "ui/app_settings.hpp"
#include "ui/modifier_names.hpp"

#include <QAction>
#include <QCoreApplication>
#include <QObject>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <stdexcept>

namespace patchy::ui {

namespace {

const QString kHotkeysSettingsGroup = QStringLiteral("hotkeys");
// Newline-separated: shortcut text can itself contain ';' or ',' (Ctrl+; is a
// Patchy default), so visible separators cannot round-trip every sequence.
const QString kStorageSeparator = QStringLiteral("\n");

QStringList sorted_portable_strings(const QList<QKeySequence>& shortcuts) {
  QStringList texts;
  for (const auto& shortcut : shortcuts) {
    if (!shortcut.isEmpty()) {
      texts << shortcut.toString(QKeySequence::PortableText);
    }
  }
  texts.sort();
  return texts;
}

}  // namespace

QString clean_action_text(const QAction* action) {
  if (action == nullptr) {
    return {};
  }
  auto source = action->text();
  // A Hebrew or Arabic menu text ends in its accelerator, "(&F)", the English letter in
  // parentheses: that is a key hint, not part of the command's name.
  if (source.contains(QChar(0x2067))) {
    static const QRegularExpression accelerator(QStringLiteral("\\s*\\(&[A-Za-z0-9]\\)"));
    source.remove(accelerator);
  }
  QString label;
  label.reserve(source.size());
  for (qsizetype index = 0; index < source.size(); ++index) {
    if (source[index] != QLatin1Char('&')) {
      label += source[index];
      continue;
    }
    if (index + 1 < source.size() &&
        source[index + 1] == QLatin1Char('&')) {
      label += QLatin1Char('&');
      ++index;
    }
  }
  return label.trimmed();
}

QString action_shortcut_text(const QAction* action) {
  if (action == nullptr) {
    return {};
  }
  QStringList shortcut_labels;
  for (const auto& shortcut : action->shortcuts()) {
    if (!shortcut.isEmpty()) {
      shortcut_labels << shortcut.toString(QKeySequence::NativeText);
    }
  }
  return shortcut_labels.join(QStringLiteral(", "));
}

void refresh_action_tooltip(QAction* action) {
  if (action == nullptr || action->isSeparator()) {
    return;
  }
  const auto label = clean_action_text(action);
  const auto shortcut = action_shortcut_text(action);
  auto tooltip = shortcut.isEmpty() ? label : QObject::tr("%1 (%2)").arg(label, shortcut);
  const auto detail_source = action->property(kActionTooltipDetailProperty).toString();
  if (!detail_source.isEmpty()) {
    const auto detail_bytes = detail_source.toUtf8();
    // The detail is a sentence, not a shortcut chip, so its modifier names are spelled out
    // for the platform. The chip above already carries Qt's native glyphs.
    tooltip += QLatin1Char('\n') +
               resolve_modifier_names(
                   QCoreApplication::translate("patchy::ui::MainWindow", detail_bytes.constData()));
  }
  action->setToolTip(tooltip);
}

HotkeyResolution resolve_hotkey_assignments(const std::vector<HotkeyCommand>& commands,
                                            const HotkeyOverrideMap& overrides) {
  HotkeyResolution result;
  QHash<QKeySequence, QString> claimed;
  for (const auto& command : commands) {
    const auto it = overrides.constFind(command.id);
    if (it == overrides.constEnd()) {
      continue;
    }
    QList<QKeySequence> kept;
    for (const auto& sequence : *it) {
      if (sequence.isEmpty()) {
        continue;
      }
      if (const auto owner = claimed.value(sequence); !owner.isEmpty()) {
        result.suppressions.push_back({command.id, sequence, owner});
        continue;
      }
      claimed.insert(sequence, command.id);
      kept << sequence;
    }
    result.effective.insert(command.id, kept);
  }
  for (const auto& command : commands) {
    if (overrides.contains(command.id)) {
      continue;
    }
    QList<QKeySequence> kept;
    for (const auto& sequence : command.default_shortcuts) {
      if (sequence.isEmpty()) {
        continue;
      }
      if (const auto owner = claimed.value(sequence); !owner.isEmpty()) {
        result.suppressions.push_back({command.id, sequence, owner});
        continue;
      }
      claimed.insert(sequence, command.id);
      kept << sequence;
    }
    result.effective.insert(command.id, kept);
  }
  return result;
}

QString hotkey_shortcuts_to_storage(const QList<QKeySequence>& shortcuts) {
  QStringList texts;
  for (const auto& shortcut : shortcuts) {
    if (!shortcut.isEmpty()) {
      texts << shortcut.toString(QKeySequence::PortableText);
    }
  }
  return texts.join(kStorageSeparator);
}

QList<QKeySequence> hotkey_shortcuts_from_storage(const QString& stored) {
  QList<QKeySequence> shortcuts;
  const auto parts = stored.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (const auto& part : parts) {
    const auto sequence = QKeySequence::fromString(part.trimmed(), QKeySequence::PortableText);
    if (!sequence.isEmpty() && !shortcuts.contains(sequence)) {
      shortcuts << sequence;
    }
  }
  return shortcuts;
}

bool hotkey_shortcut_lists_equivalent(const QList<QKeySequence>& a, const QList<QKeySequence>& b) {
  return sorted_portable_strings(a) == sorted_portable_strings(b);
}

HotkeyRegistry::HotkeyRegistry() {
  load_overrides();
}

void HotkeyRegistry::register_command(QAction* action, QString id, QList<QKeySequence> default_shortcuts,
                                      QString category) {
  if (action == nullptr || id.isEmpty()) {
    return;
  }
  if (find_command(id) != nullptr) {
    throw std::logic_error("Duplicate hotkey command id: " + id.toStdString());
  }
  default_shortcuts.removeAll(QKeySequence());
  commands_.push_back({std::move(id), std::move(category), action, std::move(default_shortcuts)});
}

void HotkeyRegistry::unregister_command(const QString& id) {
  commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
                                 [&id](const HotkeyCommand& command) { return command.id == id; }),
                  commands_.end());
}

void HotkeyRegistry::set_default_shortcuts(const QString& id, QList<QKeySequence> default_shortcuts) {
  const auto it = std::find_if(commands_.begin(), commands_.end(),
                               [&id](const HotkeyCommand& command) { return command.id == id; });
  if (it == commands_.end()) {
    return;
  }
  default_shortcuts.removeAll(QKeySequence());
  it->default_shortcuts = std::move(default_shortcuts);
}

const HotkeyCommand* HotkeyRegistry::find_command(const QString& id) const {
  const auto it = std::find_if(commands_.begin(), commands_.end(),
                               [&id](const HotkeyCommand& command) { return command.id == id; });
  return it != commands_.end() ? &*it : nullptr;
}

HotkeyResolution HotkeyRegistry::resolution() const {
  return resolve_hotkey_assignments(commands_, overrides_);
}

void HotkeyRegistry::apply_overrides(HotkeyOverrideMap overrides) {
  for (auto it = overrides.begin(); it != overrides.end();) {
    const auto* command = find_command(it.key());
    if (command == nullptr || hotkey_shortcut_lists_equivalent(it.value(), command->default_shortcuts)) {
      it = overrides.erase(it);
    } else {
      ++it;
    }
  }
  overrides_ = std::move(overrides);
  persist_overrides();
  apply_to_actions();
}

void HotkeyRegistry::apply_to_actions() {
  const auto resolved = resolution();
  for (const auto& command : commands_) {
    auto* action = command.action.data();
    if (action == nullptr) {
      continue;
    }
    action->setShortcuts(resolved.effective.value(command.id));
    action->setShortcutContext(Qt::ApplicationShortcut);
    refresh_action_tooltip(action);
  }
}

void HotkeyRegistry::load_overrides() {
  overrides_.clear();
  auto settings = app_settings();
  settings.beginGroup(kHotkeysSettingsGroup);
  const auto keys = settings.childKeys();
  for (const auto& key : keys) {
    overrides_.insert(key, hotkey_shortcuts_from_storage(settings.value(key).toString()));
  }
  settings.endGroup();
}

void HotkeyRegistry::persist_overrides() const {
  auto settings = app_settings();
  settings.remove(kHotkeysSettingsGroup);
  settings.beginGroup(kHotkeysSettingsGroup);
  for (auto it = overrides_.constBegin(); it != overrides_.constEnd(); ++it) {
    settings.setValue(it.key(), hotkey_shortcuts_to_storage(it.value()));
  }
  settings.endGroup();
}

}  // namespace patchy::ui
