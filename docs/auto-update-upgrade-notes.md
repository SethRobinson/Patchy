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

A test that starts the interactive app with a profile it wrote itself (the MCP attachment
tests in `tests/mcp_client_tests.py`, `tests/flatpak_mcp_tests.py` and
`tests/appimage_mcp_tests.py`) writes `updates/neverShowReleaseNotes=true` into it: such a
profile has settings and no record, so the app would wait in the modal dialog and the
attached workspace would stay unavailable (the 1.53 release checks).

## The setting

`updates/neverShowReleaseNotes` (bool, permanent key, default false) turns the startup dialog
off. Two controls show it and both write it, so they always agree
(`release_notes_after_update_enabled`, `set_release_notes_after_update_enabled`):

- **Never show again** in the dialog (`postUpgradeNotesNeverCheck`) writes at once.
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
and the All release notes link. It reads and writes no version record. Its Never show again
box shows the stored choice, so it is also where a dialog turned off there can be turned on
again. If the bundled notes cannot be read it says "Release notes could not be loaded."

## The bundled notes

The build embeds the current README release entry and all entries in RELEASE-HISTORY.md
in the executable, including the Flatpak (`scripts/bundle-release-notes.py`, the
`release_history` resource). The build reads these entries before packaging,
because the online manifest is announced afterward. Both dialogs use the same JSON format,
language selection and Markdown browser. The offline dialog reads only its Qt resource
and works with automatic update checks disabled.

## Tests

`tests/ui/post_upgrade_notes_tests.cpp`: `ui_post_upgrade_notes_record_and_display_offline`
(the record, crossed releases, Never show again),
`ui_post_upgrade_notes_old_profile_shows_the_running_version_once` (old profile once, new
profile silent, the setting respected), `ui_help_whats_new_opens_the_notes_dialog` and
`ui_whats_new_preference_round_trips_with_the_dialog_checkbox`.
