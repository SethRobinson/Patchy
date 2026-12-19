#pragma once

// Install Script from URL / Install Script from File (docs/scripting-packages.md): what
// a download or a picked file holds, how it compares with what is installed, and the
// write into the user scripts folder. No widgets here (script_install_dialog.hpp shows
// them); nothing here runs a script.
//
// A download is a raw script (.js text) or a script package (a zip: a .patchyscript file
// or a plain .zip), told apart by its content. A package holds one or more .js files and
// the folders they read, at the zip root or inside exactly one top folder, plus an
// optional script.json; it installs as <user scripts>/<name>/. A raw script installs as
// <user scripts>/<name>.js.

#include "ui/package_archive.hpp"
#include "ui/package_info.hpp"
#include "ui/script_folders.hpp"
#include "ui/theme_file.hpp"

#include <QByteArray>
#include <QLatin1StringView>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>
#include <vector>

namespace patchy::ui {

// The script package file extension and its manifest's name: permanent file-format
// tokens (AGENTS.md), never renamed.
inline constexpr QLatin1StringView kScriptPackageExtension{".patchyscript"};
inline constexpr QLatin1StringView kScriptPackageManifest{"script.json"};

// ".patchyscript", any case (a dropped file of this type opens the install dialog).
[[nodiscard]] bool is_script_package_file_name(const QString& file_name);

// The address an install downloads from, from what the user typed: https only (anything
// else is an error with a plain message). A GitHub file page (github.com/<owner>/<repo>/
// blob/<ref>/<path>) becomes its raw.githubusercontent.com address, and a gist page
// (gist.github.com/<user>/<id>) its "/raw" address, which GitHub redirects to the gist's
// first file. Query and fragment are dropped from a rewritten address.
struct ScriptUrlCheck {
  QUrl url;       // valid when error is empty
  QString error;  // translated
};
[[nodiscard]] ScriptUrlCheck script_install_url(const QString& text);

// A name for a file or folder in the user scripts folder: letters, digits, spaces and
// "-_.()+" kept, everything else dropped, no leading or trailing dot or space, no Windows
// device name, at most 64 characters. Empty when nothing usable is left.
[[nodiscard]] QString sanitize_script_install_name(const QString& name);

enum class ScriptInstallKind { Script, Package };

struct ScriptInstallFile {
  QString path;  // "/"-separated, relative to the install target (a package's folder)
  QByteArray bytes;
};

struct ScriptInstallScript {
  QString path;  // relative to the install target; "" for a raw script (the target itself)
  QString display_name;
  ScriptMetadata meta;
};

struct ScriptInstallPlan {
  ScriptInstallKind kind = ScriptInstallKind::Script;
  QString source;        // the URL or the native file path, as the dialog shows it
  QString install_name;  // "suite.js" or "Patchy Suite": the entry in the user scripts folder
  QString display_name;  // what the dialog calls it: @name, script.json "name", else install_name
  // version, author, homepage, description, minPatchyVersion: a package's script.json, a
  // raw script's header lines.
  ThemeInfo info;
  std::vector<ScriptInstallFile> files;  // a package's files in path order; one for a raw script
  std::vector<ScriptInstallScript> scripts;
  qint64 total_bytes = 0;
  QStringList warnings;  // translated: ignored script.json keys and header lines
};

struct ScriptInstallInspection {
  std::optional<ScriptInstallPlan> plan;
  QString error;  // translated; set when plan is empty
};

// Reads a download or a picked file. `name_hint` is the file name the bytes came under
// (the last segment of the final URL, the picked file's name); `source` is what the
// dialog shows as the origin.
[[nodiscard]] ScriptInstallInspection inspect_script_install(const QByteArray& bytes, const QString& name_hint,
                                                             const QString& source,
                                                             const PackageArchiveLimits& limits = {});

// What the install would replace.
struct ScriptInstallTarget {
  QString path;  // absolute
  bool exists = false;
  bool wrong_kind = false;     // a file where a package folder goes, or a folder where a script goes
  QString installed_version;   // the installed script's @version or the package's script.json version
  QString installed_display_name;
  PackageVersionOrder order = PackageVersionOrder::Unknown;  // incoming against installed
};
[[nodiscard]] ScriptInstallTarget script_install_target(const ScriptInstallPlan& plan, const QString& user_root);

// Non-empty (translated) when the plan cannot install under its name: a package named
// like a top-level bundled scripts folder ("Games", "Utilities"), whose folder in the user
// scripts folder holds the user's edited copies of bundled scripts.
[[nodiscard]] QString script_install_name_conflict(const ScriptInstallPlan& plan, const QString& bundled_root);

// Writes the plan into `user_root`. A raw script goes through write_file_bytes_atomically;
// a package is written whole into a ".patchy-install-" folder inside `user_root`, then
// renamed into place (an existing folder is first renamed aside and removed only once the
// new one is in place), so a failed install leaves the old version and nothing half
// written. Returns false with a translated `error` on failure.
bool install_script_plan(const ScriptInstallPlan& plan, const QString& user_root, QString* error,
                         QString* installed_path = nullptr);

// Removes a staging or replaced folder an install left (a crash between the steps):
// only a direct child of `user_root` whose name starts with ".patchy-install-" or
// ".patchy-replaced-", never following a link or junction inside it.
bool remove_script_install_leftover(const QString& user_root, const QString& folder);

// Human-readable size for the file list ("12 KB").
[[nodiscard]] QString script_install_size_text(qint64 bytes);

}  // namespace patchy::ui
