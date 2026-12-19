#pragma once

#include <QIcon>
#include <QImage>
#include <QLatin1StringView>
#include <QString>
#include <QStringList>

#include <vector>

namespace patchy::ui {

// Folders below the user scripts root whose names start with this are an install's
// staging or replaced copies (script_install.cpp): never scanned, never listed.
inline constexpr QLatin1StringView kScriptInstallStagingPrefix{".patchy-"};

// One node of the script browser model shared by the File > Scripts menu and
// the Script Manager tree (docs/scripting.md). Folders carry children; files
// carry the absolute path to load/run. A bundled script shadowed by a user
// copy at the same relative path reports the USER copy as `path` (is_override
// set) and keeps the original in `bundled_path` so Revert to Bundled works.
struct ScriptFolderEntry {
  QString name;           // file base name (no extension) or raw folder name
  QString file_name;      // files: name with extension ("breakout.js"); empty for folders
  QString relative_path;  // "/"-separated path below the root ("Games/breakout.js")
  QString path;           // absolute path to load/run; empty for folders
  QString bundled_path;   // overridden bundled original; empty otherwise
  QString display_name;   // "@name" header directive; falls back to `name`
  QString description;    // "@description" header directive (may span lines)
  QString author;         // "@author" header directive
  QString homepage;       // "@homepage" header directive, a validated http(s) address; empty when none
  QString version;        // "@version" header directive (free text, "1.2")
  QString cli_example;    // "@cli" header directive (example command-line tokens)
  QString hotkey;         // "@hotkey" header directive, PortableText; empty = no default shortcut
  QString icon_path;      // sidecar icon PNG (user copy wins); empty = none
  bool is_folder{false};
  bool is_override{false};
  bool opens_window{false};  // "@window" header directive
  std::vector<ScriptFolderEntry> children;
};

// Directives read from the comment block at the top of a script (docs/
// scripting.md): "// @name Breakout" sets the display name, "// @description
// ..." the hover-card blurb (repeated lines join with a space), "// @author
// ..." the credit line, "// @window" declares that the script creates its
// own window or document, "// @cli ..." holds the extra tokens of the
// script's command-line example (repeated lines join with a space), and
// "// @hotkey Ctrl+Alt+D" is the script's DEFAULT shortcut (a Preferences >
// Hotkeys override always wins; see docs/scripting.md "Script hotkeys").
// "// @homepage https://..." is the author's page (http or https only, script_install.hpp
// docs/scripting-packages.md), "// @version 1.2" the script's own version and
// "// @minPatchyVersion 1.20" the oldest Patchy it is made for (dotted digits).
// Parsing stops at the first non-comment line (30 lines max).
struct ScriptMetadata {
  QString name;
  QString description;
  QString author;
  QString homepage;            // validated http(s) address; empty when absent or refused
  QString version;             // trimmed, at most 32 characters
  QString min_patchy_version;  // dotted digits ("1.20"); empty when absent or invalid
  QString cli_example;
  QString hotkey;  // validated PortableText ("Ctrl+Alt+D"); empty when absent or invalid
  bool opens_window{false};
  // Header lines that were ignored (a refused @homepage, a malformed @minPatchyVersion),
  // translated, one line each. The Script Manager prints them when it loads the script and
  // the install dialog lists them.
  QStringList warnings;
};
[[nodiscard]] ScriptMetadata read_script_metadata(const QString& path);
// The same directives read from a script's text (the install dialog reads a download).
[[nodiscard]] ScriptMetadata parse_script_metadata(const QString& source);

// The HotkeyRegistry command id of a script: "script." plus its relative path
// percent-encoded ("Utilities/foo.js" -> "script.Utilities%2Ffoo.js"). A
// persisted identifier (the user's hotkey override is stored under it): the
// encoding never changes. The relative path is unique across the merged scan
// (a user copy at the same path shadows the bundled script), so a shadow
// override keeps the hotkey and so does a future bundled script at that path.
[[nodiscard]] QString script_hotkey_command_id(const QString& relative_path);

// The copyable "run this script from a terminal" example the Script Manager
// shows: exe path, --run-script with the quoted script path, then the
// script's @cli tokens verbatim. Without @cli, active-document scripts (no
// @window) get an "example.png" positional placeholder; @window scripts get
// the bare command. Empty inputs simply produce a shorter command - never an
// error (metadata may be missing entirely).
//
// The exe token is quoted only when the path actually needs it: an unquoted
// program path is the one form that runs as pasted in Command Prompt,
// PowerShell, AND batch files, while a quoted first token flips PowerShell
// into expression mode ("Unexpected token" errors). When quoting is
// unavoidable (spaces - think Program Files), the two shells genuinely
// diverge: PowerShell needs the call operator ("& ") in front and cmd
// rejects it, so ask for each flavor and show both when they differ.
enum class CliShell { CommandPrompt, PowerShell };
[[nodiscard]] QString script_cli_example_command(const QString& exe_path,
                                                 const QString& script_path,
                                                 const ScriptMetadata& meta,
                                                 CliShell shell = CliShell::CommandPrompt);

// Recursively scans one scripts root: *.js files plus subfolders, folders
// first (by name), then files sorted by display name case-insensitively.
// Empty folders are dropped, and so are the ".patchy-" folders an install stages
// in (script_install.hpp). File entries carry their header metadata and the
// sibling <base>.png icon when present.
[[nodiscard]] std::vector<ScriptFolderEntry> scan_script_folder(const QString& root);

// The merged model: bundled entries overlaid by user shadow copies at the same
// relative path, plus the user's own non-overriding scripts as a second tree
// ("My Scripts" shows only those). A user <base>.png also overrides a bundled
// script's icon on its own, independent of whether the .js is overridden.
struct ScriptScan {
  std::vector<ScriptFolderEntry> bundled;
  std::vector<ScriptFolderEntry> user;
};
[[nodiscard]] ScriptScan scan_scripts(const QString& bundled_root, const QString& user_root);

// Translated display name for the well-known bundled folder names (Games,
// Demos, Effects, Utilities); any other folder shows its raw on-disk name.
[[nodiscard]] QString script_folder_display_name(const QString& folder_name);

// Relative path of `path` under `root`, empty when `path` is not inside
// `root` (including the different-drive case, where QDir::relativeFilePath
// returns an absolute path instead of a ".."-prefixed one).
[[nodiscard]] QString relative_path_under(const QString& root, const QString& path);

// Where "Set Icon..." writes a script's icon: the user scripts root at the
// script's relative path with a .png extension. Bundled scripts stay pristine
// (the user icon shadows them); a user script's relative path already sits
// below the user root, so its icon lands beside the .js.
[[nodiscard]] QString script_icon_write_target(const QString& user_root,
                                               const QString& relative_path);

// Center-crops `image` to a square, smooth-scales it to 128x128 (large enough
// for the hover card; the tree scales down), and writes it to `target`
// (creating parent folders). False when the image is null or the write fails.
bool write_script_icon(const QImage& image, const QString& target);

// The icon shown for a script entry: its sidecar PNG when present and
// readable, else the generic code-drawn JS-page icon.
[[nodiscard]] QIcon script_entry_icon(const ScriptFolderEntry& entry);
[[nodiscard]] QIcon script_generic_icon();
// Code-drawn folder icon for the tree's folder and root rows.
[[nodiscard]] QIcon script_folder_icon();
// The red octagon stop sign (the Script Manager's Stop button and the
// running-script stop panel).
[[nodiscard]] QIcon script_stop_icon();
// The "C:\_" terminal window (the Script Manager's command-line example
// button).
[[nodiscard]] QIcon script_cli_icon();

}  // namespace patchy::ui
