# Homebrew on macOS

Child of [auto-update.md](auto-update.md). Read it before changing the macOS update prompt or
the Homebrew cask detection.

Patchy is offered to Homebrew as the cask `patchy` (GitHub issue 9): Apple silicon only, from
the notarized `PatchyMacOS.dmg` release asset. Homebrew's bot bumps the cask within hours of
each GitHub release. Patchy on macOS never installs an update itself (its prompt only opens
the dmg in the browser), so the cask does not set `auto_updates`, and a Homebrew user who
installs a newer dmg by hand leaves brew's record behind. The prompt therefore points those
users at brew.

## Detection

`running_copy_installed_by_homebrew` (`src/ui/update_installer.cpp`) is true when the running
executable is `Patchy.app/Contents/MacOS/...` and `homebrew_cask_owns_app` accepts that bundle:

- the bundle is named `Patchy.app` and sits directly in `/Applications` or `~/Applications`
  (where the cask's `app` artifact moves it; `--appdir` elsewhere is not detected), and
- `/opt/homebrew/Caskroom/patchy` (Apple silicon) or `/usr/local/Caskroom/patchy` (Intel) is a
  folder.

It reads only those fixed local paths and never runs `brew` (slow, and possibly absent from a
Finder-launched app's `PATH`). Off macOS it is always false. A dmg copy dragged over a cask
install still counts as Homebrew, which is right: `brew upgrade` takes over from there.

## Prompt

`MainWindow::show_update_available` (`src/ui/main_window_files.cpp`), macOS branch: a Homebrew
copy says it was installed with Homebrew and shows `homebrew_upgrade_command()`
(`brew upgrade --cask patchy`), with **Copy Command** (`updateCopyCommandButton`, the default;
the same button and status message as the Flatpak prompt), then **Download**
(`updateDownloadButton`, the dmg, as a fallback) and **Not Now**. Every other macOS copy keeps
the drag-to-Applications text with Download as the default. The text asks the user to quit
Patchy before running the command, since brew replaces the bundle.

## Tests

- `update_homebrew_cask_detection_needs_the_cask_folder_and_the_moved_app` (every platform):
  fake prefixes and applications folders in a Unicode test scratch folder; a missing,
  unrelated or file-shaped cask folder, a bundle elsewhere or renamed, and blank inputs are
  all rejected; the suite's own binary is never a cask install.
- `ui_update_available_dialog_offers_brew_upgrade_for_homebrew_copy` (macOS; skipped
  elsewhere): both prompts through `MainWindowTestAccess::set_homebrew_install_override`, and
  the capture `update_available_homebrew`.
- Not automated: a real `brew install --cask patchy`. Once the cask is in
  Homebrew/homebrew-cask (`https://formulae.brew.sh/api/cask/patchy.json` answers 200), check
  the prompt once on a Mac against a loopback manifest (`PATCHY_UPDATE_MANIFEST_URL`), and add
  the install line to the README's download section.
