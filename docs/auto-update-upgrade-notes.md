# Release notes after an upgrade

Interactive startup records the running version in `updates/lastRunVersion` before the
online update check. A new profile or one without a version record starts silently.
After an upgrade, one What's New dialog lists all releases crossed, newest first,
through the installed version. Restarting or running an older copy keeps the recorded version. Never show again sets `updates/neverShowReleaseNotes` for future upgrades.
Script, export, screenshot, connector, stress and startup benchmark runs leave the record alone.

The build embeds the current README release entry and all entries in RELEASE-HISTORY.md
in the executable, including the Flatpak. The build reads these entries before packaging,
because the online manifest is announced afterward. Both dialogs use the same JSON format,
language selection and Markdown browser. The post-upgrade dialog reads only its Qt resource
and works with automatic update checks disabled.
