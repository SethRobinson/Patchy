# Homebrew on macOS

Child of [auto-update.md](auto-update.md). Read it before changing the macOS update prompt or
the Homebrew cask detection.

Patchy is in Homebrew as the cask `patchy` (GitHub issue 9; homebrew-cask PR 312845, merged
December 20, 2026 with 1.57): Apple silicon only, from the notarized `PatchyMacOS.dmg` release
asset. Users install it with `brew install --cask patchy` (the README's download table).
Patchy on macOS never installs an update itself (its prompt only opens the dmg in the
browser), so the cask does not set `auto_updates`, and a Homebrew user who installs a newer dmg
by hand leaves brew's record behind. The prompt therefore points those users at brew.

## The cask

`Casks/p/patchy.rb` in Homebrew/homebrew-cask, as merged (`version`, `sha256` and the
`depends_on` lines are Homebrew's to change; `brew info --cask patchy` or
`https://formulae.brew.sh/api/cask/patchy.json` shows the live one):

- `url "https://github.com/SethRobinson/Patchy/releases/download/v#{version}/PatchyMacOS.dmg"`:
  the versioned tag path, not `latest/download`, so the tag form `v<major>.<minor>` and the
  asset name are part of the contract ([release-process-github.md](release-process-github.md)).
- `livecheck` reads the repository's tags with `regex(/^v?(\d+(?:\.\d+)+)$/i)`, which skips
  `ai-models-<n>` and other non-version tags.
- `depends_on arch: :arm64` and `depends_on macos: :monterey` (the app's
  `LSMinimumSystemVersion` is 12.0).
- `app "Patchy.app"`: the bundle sits at the top of the dmg.
- `zap trash:` `~/Library/Application Support/RTsoft/Patchy`,
  `~/Library/Preferences/com.rtsoft.patchy.plist` and
  `~/Library/Saved Application State/com.rtsoft.patchy.savedState`, then `rmdir`
  `~/Library/Application Support/RTsoft`. These follow the organization and application names
  and the bundle identifier, which are persisted identifiers anyway.

Changing any of these (a new minimum macOS, an Intel or universal dmg, another asset name or
tag form, a new settings folder) needs a cask change in the same release. Homebrew's AI policy
requires a human author who answers review questions in person: Seth opens those pull requests by
hand, and an assistant never writes, opens or comments on a Homebrew pull request or issue (it
may draft the diff for Seth).

## Releases

The cask has `autobump`: Homebrew's bot reads livecheck a few times a day and commits the new
version and sha256 itself, so a release needs no pull request. Two checks guard it:

- Before publishing, `verify-mac.sh` checks the mounted dmg against the cask (`== HOMEBREW CASK
  CONTRACT ==`): `Patchy.app` at the top, bundle identifier `com.rtsoft.patchy`, the release
  version, `LSMinimumSystemVersion` 12.0, an arm64 executable and a tag the livecheck regex
  reads. A failure means the cask must change before the release ships.
- After publishing (release order step 7 in [release-process.md](release-process.md#release-order)),
  `python scripts/release/check-homebrew-cask.py --version <version> --dmg
  build/package/Patchy-<version>.dmg` reads the live cask and compares its version, URL and
  sha256 with the published dmg. Exit 0 passes, 2 means the bot has not bumped it yet (check
  again later; it usually lands within a few hours), 1 is a mismatch and 3 a read failure. If a
  day passes at 2, tell Seth: `brew bump-cask-pr patchy --version <version>` is for Seth to run.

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
- Not automated: a real `brew install --cask patchy` and the prompt it leads to. Seth checked
  install, `brew audit --new`, livecheck and `uninstall --zap` on 1.56 before submitting. Still
  to do once by hand on a Mac: install the cask, then start the installed app against a loopback
  manifest that names a newer version (`PATCHY_UPDATE_MANIFEST_URL`) and confirm the Homebrew
  prompt and its copied command.
