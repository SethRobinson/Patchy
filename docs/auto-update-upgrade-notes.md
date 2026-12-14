# Release notes after an upgrade

Code: `show_upgrade_notes_if_due`, `show_whats_new` and the two setting accessors in
`src/ui/update_available_dialog.cpp`; the startup call in `src/app/main.cpp`. GitHub issue 811.

## At startup

Interactive startup records the running version in `updates/lastRunVersion` before the
online update check, then decides what to show:

- **A recorded older version:** one What's New dialog lists all releases crossed, newest
  first, through the installed version.
- **No record in a profile that already existed:** Patchy 1.51 and earlier kept no record, so
  this is an upgrade from one of them. The dialog shows the running version's notes once,
  with the closing line that points at the full list. It cannot know which versions were
  crossed; Help > What's New shows the earlier ones.
- **No record in a new profile:** nothing. A first install has nothing to compare.
- Restarting or running an older copy keeps the recorded version and shows nothing.

"Already existed" is `profile_existed_at_startup` in `main.cpp`: whether `app_settings()` held
any key right after the QApplication was built, before this run writes its first setting. Only
`migrate_legacy_settings` runs earlier, and it only moves an older Patchy's file into place,
which is an existing profile. Reading it that early needs no list of the keys Patchy writes
while it starts, so a new startup write can never make a first install look upgraded. Keep the
read ahead of anything that writes a setting. A profile first written by a script, export or
connector run (they share the brush and recent-file settings) counts as existing, so the first
interactive start after one shows the running version's notes once.

Script, export, screenshot, connector, stress and startup benchmark runs leave the record alone.

### Placement

`main.cpp` asks for the dialog right after the main window's first `show()`, before the
update check, recovery and the command-line opens. The window system has not placed the
window then: an X11 window manager reports the maximized size some turns after the map, and
on Wayland `MainWindow` asks for its restored maximize one turn after the first show (issue
132) while the compositor, which alone places windows there, centers the dialog on its parent
as the parent is at that moment. Opened at once, What's New sat low and to the right of a
maximized window on KDE (issue 811). So `show_upgrade_notes_if_due` first calls
`wait_for_window_to_settle` (`dialog_utils.hpp`) on a showing parent: a local event loop with
user input left queued, until the window is exposed, has not moved, resized or changed state
for `kWindowSettleQuietMs` (80), and, when maximized or full screen, has reached about its
screen's size; `kWindowSettleLimitMs` (1000) ends it whatever the window does. A window
closed during the wait gets no dialog. The wait runs only when a dialog is due, and
`main.cpp` holds forwarded launch requests back through it as the open dialog does. The
dialog's parent is the main window, so it is that window's transient child.

A test that starts the interactive app with a profile it wrote itself (the MCP attachment
tests in `tests/mcp_client_tests.py`, `tests/flatpak_mcp_tests.py` and
`tests/appimage_mcp_tests.py`) writes `updates/neverShowReleaseNotes=true` into it: such a
profile has settings and no record, so the app would wait in the modal dialog and the
attached workspace would stay unavailable (the 1.53 release checks).

## The setting

`updates/neverShowReleaseNotes` (bool, permanent key, default false) turns the startup dialog
off. Two controls show it and both write it, so they always agree
(`release_notes_after_update_enabled`, `set_release_notes_after_update_enabled`):

- **Don't show What's New after future updates** in the dialog after an upgrade
  (`postUpgradeNotesNeverCheck`) writes at once. A muted line above it
  (`postUpgradeNotesOnceLabel`, `@hint_text`) says the notes show once after each update and
  that Help > What's New opens them at any time, so the box does not read as "hide these
  notes" (local-083). The dialog opened from Help has neither.
- **Show What's New after an update** in Preferences > Application
  (`preferencesShowWhatsNewCheck`) is the same value inverted and writes on OK, only when
  changed. It is there with update checks unavailable too (a store build): the notes are built in.

The version is recorded even while the dialog is off, so turning it back on shows only later
upgrades.

## Help > What's New

`help.whats_new` (`helpWhatsNewAction`, no default shortcut, `QAction::NoRole`) sits above
About Patchy and opens the same dialog (`postUpgradeNotesDialog`) at any time, whatever the
setting says: the running version first, then the releases before it,
`kReleaseNotesMaxVersions` (10) in all, then "Older versions are in the full release notes."
and the All release notes link. It reads and writes no version record and no setting. It has
no opt-out box (`ReleaseNotesOpening::FromHelp`): the user asked for the notes, and
Preferences > Application turns the startup dialog off and on. If the bundled notes cannot be
read it says "Release notes could not be loaded."

## The bundled notes

The build embeds the current README release entry and all entries in RELEASE-HISTORY.md
in the executable, including the Flatpak (`scripts/bundle-release-notes.py`, the
`release_history` resource). The build reads these entries before packaging,
because the online manifest is announced afterward. Both dialogs use the same JSON format,
language selection and Markdown browser. The offline dialog reads only its Qt resource
and works with automatic update checks disabled.

## Tests

`tests/ui/post_upgrade_notes_tests.cpp`: `ui_post_upgrade_notes_record_and_display_offline`
(the record, crossed releases, the opt-out box),
`ui_post_upgrade_notes_old_profile_shows_the_running_version_once` (old profile once, new
profile silent, the setting respected), `ui_help_whats_new_opens_the_notes_dialog` (no
checkbox there), `ui_whats_new_preference_round_trips_with_the_dialog_checkbox`,
`ui_whats_new_never_show_again_is_only_in_the_upgrade_dialog` and
`ui_post_upgrade_notes_open_after_the_window_settles` (a window maximized before its show and
one maximized a turn after it: the dialog shows only once the owner has its final frame, and
centers on it; the wait's quiet time, limit and closed-window answer).

Checking the placement on Linux needs a window manager, which the offscreen suites lack: on
the KDE rig (`scripts/dev/wayland-kde/kwin-rig.sh`) start Patchy with a `PATCHY_SETTINGS_DIR`
whose `Patchy.ini` holds `updates/lastRunVersion` of an older version, `window/maximized=true`
and a `window/normalGeometry` off the screen's center, once with `QT_QPA_PLATFORM=wayland`
and once with `xcb`, then compare the two frames `kwin-rig.sh list` prints.
