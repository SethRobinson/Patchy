#pragma once

// The dialogs of Install Script from URL / Install Script from File
// (docs/scripting-packages.md): the address dialog with its download progress, and the
// confirmation that shows what will be installed, how it compares with what is
// installed, and what an installed script can do. Install stays disabled until the user
// ticks the risk box, which starts unticked in every dialog: nothing remembers it.

#include "ui/script_install.hpp"

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <optional>

class QWidget;

namespace patchy::ui {

struct ScriptInstallDownloadResult {
  QByteArray bytes;
  QString name_hint;  // the last path segment of the address the body came from
  QString source;     // the address as the confirmation shows it
};

// Asks for an address and downloads it (Cancel aborts the download); nullopt when the
// user cancels. Writes nothing.
[[nodiscard]] std::optional<ScriptInstallDownloadResult> request_script_install_download(QWidget* parent);

// The confirmation. True only when the user ticked the risk box and pressed Install
// (Update, Reinstall, Replace). Writes nothing.
[[nodiscard]] bool request_script_install_confirmation(QWidget* parent, const ScriptInstallPlan& plan,
                                                       const ScriptInstallTarget& target);

}  // namespace patchy::ui
