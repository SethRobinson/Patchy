# Script packages and installing scripts

File > Scripts > Install Script from URL... (`file.scripts.install_from_url`) and Install
Script from File... (`file.scripts.install_from_file`) put a script or a script package into
the user scripts folder. Dropping a `.patchyscript` file on the main window, or
double-clicking one where Patchy is installed, runs the file install. Parent:
[scripting.md](scripting.md).

## Where things live

- `src/ui/script_install.{hpp,cpp}`: the plan (`inspect_script_install`), the comparison
  with what is installed (`script_install_target`), the bundled-folder name check and the
  write (`install_script_plan`, `remove_script_install_leftover`). No widgets.
- `src/ui/script_install_download.{hpp,cpp}`: `ScriptInstallDownload`, the one GET.
- `src/ui/script_install_dialog.{hpp,cpp}`: the address dialog (`installScriptUrlDialog`)
  and the confirmation (`installScriptDialog`).
- `src/ui/package_archive.{hpp,cpp}`: the rules every zip package shares with theme
  packages: `PackageArchiveLimits`, `is_safe_package_path`, `is_safe_package_zip_entry`,
  `looks_like_zip`. `ThemePackageLimits` takes its defaults from it.
- `src/ui/package_info.{hpp,cpp}`: dotted versions (`is_dotted_version`,
  `compare_package_versions`, `patchy_older_than`, which `theme_needs_newer_patchy` uses),
  `homepage_url` and `set_author_link_label`.
- `MainWindow::install_script_from_url`, `install_script_from_file`, `install_script_bytes`
  (main_window_scripting.cpp); the drop in `open_dropped_files` and the double-click in
  `open_command_line_files` (main_window_files.cpp).
- Tests: `tests/ui/script_install_tests.cpp` (`ui_script_install_*`), the two dialogs in
  `ui_offscreen_dialog_sweep_is_themed_in_both_schemes`.

## Rules

- **https only.** `script_install_url` refuses every other scheme with a plain message, for
  the typed address and for every redirect (`ScriptInstallDownload` follows redirects by
  hand, at most 5, each host resolved first through `resolve_host_first`). A
  `github.com/<owner>/<repo>/blob|raw/<ref>/<path>` page becomes its
  `raw.githubusercontent.com` address; a `gist.github.com/<user>/<id>` page its `/raw`
  address (GitHub redirects that to the gist's first file). The test seam
  `set_script_install_url_rewrite_for_testing` points the fetch at a loopback server; it
  never changes what the address field accepts.
- **Content decides.** Zip signature: a package (a `.patchyscript`, a `.zip`, or any name).
  Otherwise strict UTF-8 text without NUL bytes is a raw script; an HTML page gets "use the
  raw link". A zip with `theme.json` and no `script.json` is refused as a theme package.
- **Limits** (`PackageArchiveLimits`, the theme package numbers): a download or file of
  64 MB, a raw script or a file inside of 16 MB, 64 MB unpacked, 2048 files. Every entry
  name is checked before anything is read; one with `..`, a drive letter, a backslash or a
  leading `/` refuses the whole package.
- **Layout and name.** Files at the zip root, or all inside exactly one top folder (that
  folder is the package root); `__MACOSX/` and `.DS_Store` are dropped first. The package
  folder is `script.json`'s `"name"`, else the one top folder, else the file name without
  its extension, through `sanitize_script_install_name` (letters, digits, space and
  `-_.()+`, no leading or trailing dot or space, a device name gets `_`, 64 characters).
  A raw script installs as `<name>.js` (the file or URL name, else `@name`). A package
  named like a top-level bundled folder (`Games`, `Utilities`) is refused: that folder
  holds the user's edited copies of bundled scripts.
- **Versions.** `@version` / `@minPatchyVersion` header lines (script_folders.cpp) or
  `script.json`'s keys (read by `parse_theme_info`, the theme.json reader) compare with the
  installed file's header or the installed folder's `script.json`: Newer asks to update,
  Same offers Reinstall, Older warns with Cancel as the default button even after the box
  is ticked, Unknown (missing or not dotted digits) shows both as given. A
  `minPatchyVersion` above this build shows the theme wording and still installs.
- **The risk box.** The confirmation lists what an installed script can do and keeps the
  install button disabled until "I understand the risks and trust where this script came
  from" is ticked. Each dialog starts unticked; nothing stores the answer and no setting,
  script call or command skips it. The text must stay true to the API
  ([trust model](scripting.md#trust-model)): open documents, every file the user's account
  can reach (patchy.io has no path limit; UNC paths included), and Patchy's own model
  downloads, the only network the API has. Re-check it when the API gains file, process or
  network reach.
- **Writes.** A raw script goes through `write_file_bytes_atomically`. A package is written
  whole into `<user scripts>/.patchy-install-<id>/`, then renamed into place; an existing
  folder is first renamed to `.patchy-replaced-<id>` and deleted only after the new folder is
  in place, by `remove_script_install_leftover`, which accepts only its own two prefixes
  directly under the user root and never follows a link or junction. `scan_into` skips
  every `.patchy-` folder, so a crash between the steps shows nothing. Cancel at any step
  writes nothing (`ui_script_install_cancel_at_any_step_writes_nothing`). Nothing runs.
- **Files.** A picked or dropped file is the user's choice, so a network folder is allowed
  (the network-path invariant covers paths read from files); a device path is refused.
- **Drops.** Only `.patchyscript` opens the installer; a dropped `.zip` stays a font drop
  (`ui_script_install_drop_routes_patchyscript_and_zip`).
- **Web build.** Both commands are hidden: the scripts folder there lives in the tab's
  memory and is gone on reload, and a browser fetch is held to other sites' CORS rules.

## Double-click install

Each installer makes `.patchyscript` Patchy's own type, so opening one from a file manager
starts Patchy, or reaches the running instance, with the file. Every way a file arrives
(command line, single-instance forwarding, the macOS `QFileOpenEvent`) ends in
`MainWindow::open_command_line_files`, which picks out `.patchyscript` names (by name, before
any stat), opens the documents first, then calls `install_script_from_file` for each package
in order: one confirmation at a time, the risk box unticked every time, never the document
open path or a script run. A launch with only a package still shows the main window behind
the dialog. An unattended run (`--headless`, export, `--run-script`) installs nothing and
says so on stderr. The **Files** rule above applies: a double-clicked package on a network
share is the user's choice, like a double-clicked document; device paths are refused.
Test: `ui_script_install_forwarded_packages_open_the_install_dialog` (Unicode folder).

The registrations, all persisted identifiers
(`open_with_registration_claims_script_packages` checks them):

- **Windows** ([packaging/windows/README.md](../packaging/windows/README.md)): ProgID
  `Patchy.Script` ("Patchy Script Package", Patchy's icon, the same open command as
  `Patchy.Image`) is the default of `HKCU\Software\Classes\.patchyscript`. The portable zip
  registers nothing.
- **macOS** (`packaging/macos/Info.plist.in`): exported type
  `com.rtsoft.patchy.script-package`, conforming to `public.data` only. A zip archive type
  would let Archive Utility claim the file and Safari's "Open safe files" unzip a download
  into a folder. A document type claims it with `LSHandlerRank` Owner, role Viewer.
- **Linux**: `packaging/linux/com.rtsoft.patchy.mime.xml` declares
  `application/x-patchyscript` (glob `*.patchyscript`, sub-class of `application/zip`), and
  CMake installs it as `share/mime/packages/com.rtsoft.patchy.xml` for the Flatpak (which
  exports only app-id-named packages) and the AppImage. The desktop file's `MimeType` lists
  it. An AppImage registers nothing by itself: Help > Add Patchy to Applications Menu copies
  the package into the user's `mime/packages` and runs `update-mime-database`
  ([appimage.md](appimage.md)).

## Author home page

`// @homepage https://...` and `script.json` / `theme.json` `"homepage"` (permanent keys):
http or https with a host and no user name, else ignored with a warning (the Script
Manager console when the script loads, the install dialog, a theme's Problems list).
`set_author_link_label` shows "by <name>" as a link to it, escaping the name, the address
and the translated format; the stored URL opens (`QDesktopServices`), the tooltip is the
address. The Script Manager's hover card is a `Qt::ToolTip` window and cannot take a
click, so it shows the address as text and the clickable link is the toolbar's
`scriptEditorAuthorLabel` for the loaded script. Preferences > Themes shows the same link
(`preferencesThemeAuthor`).

## For script authors: publishing

- **One file**: publish the `.js`. Header lines: `@name`, `@author`, `@homepage`,
  `@description`, `@version` and `@minPatchyVersion` (dotted digits such as `1.20`). Give
  users the raw address (or the GitHub page; Patchy turns it into the raw one).
- **A package** (several scripts, or a script with data such as LUTs): put the `.js` files
  and their folders in one folder, add `script.json`
  (`{"name", "version", "author", "homepage", "description", "minPatchyVersion"}`, all
  optional text), zip the folder and rename the zip to `.patchyscript`. A plain `.zip`
  installs the same way. Keep to one top folder, or everything at the zip root; at most
  2048 files, 16 MB a file, 64 MB in all.
- **Finding your files**: a script reads its package's folders through
  `patchy.scriptFolder` (the folder of the script the user ran, "/" separators), for
  example `patchy.io.listFiles(patchy.scriptFolder + "/luts", "*.cube")`.
- Updating: ship the same `"name"` with a higher `"version"`; the install replaces the old
  folder whole, so keep user settings outside it (for example in
  `patchy.scripts.userFolder`).
