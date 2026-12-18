# Release process

How to cut and publish a Patchy release. Read this in full before bumping a version or running any release batch file. The per-change build/test handoff (every code change must refresh `build\opt-dev\patchy.exe`) is separate and lives in AGENTS.md. Before a release (any release batch file, upload or publish), also read [release-process-scripts.md](release-process-scripts.md) and [release-process-github.md](release-process-github.md) in full.

Related documents:

- [release-process-scripts.md](release-process-scripts.md): unattended runs of the release scripts (the automated driver, exit markers, shells, `NO_PAUSE`), the batch-file rules, `scripts\vs-env.bat`, and the relink of a running app or connector.
- [release-process-github.md](release-process-github.md): publishing the GitHub release: the stable asset names, the tag, draft, verify and publish, and the update manifest.
- [release-wasm.md](release-wasm.md): the web build, which ships with every desktop release: its build, local check and upload scripts.

## Packages and build hosts

Unchanged development builds keep their binaries and build date. Packaging must
request a new date before its build: the Windows/web builders, macOS packager and
AppImage container run `patchy_refresh_build_stamp`; the Flatpak packager generates
a manifest with a fresh `PATCHY_BUILD_STAMP_REFRESH_TOKEN`, invalidating the cached
app module. Hand-run packaging follows the same rule. Do not enable the refresh
target in the default build, which would force every unchanged build to relink.

Desktop packages also carry automatic selection: ONNX Runtime plus the 19 MB MobileSAM pair in `ai-models/` (12 MB compressed); Object Selection's High Quality model (234 MB, release `ai-models-2`) is a user download, never packaged ([ai-selection-models.md](ai-selection-models.md)), and so are the watermark models (release `ai-models-3`) and the PP-OCR text recognition models (100 MB, release `ai-models-4`: [ocr-engines.md](ocr-engines.md#pp-ocr)). Every build host runs `scripts\setup-ai-deps.ps1` (Windows) or `bash scripts/setup-ai-deps.sh` (mac/Linux) once per pinned version, and the mac host also `scripts/setup-openmp-mac.sh` (G'MIC's OpenMP, [gmic.md](gmic.md)) and `scripts/setup-qt-cocoa-patch-mac.sh` (patched Qt cocoa plugin, [building-qt.md](building-qt.md#patched-qt-cocoa-plugin-macos)); `build-release.bat` configures with `-DPATCHY_REQUIRE_AI_SELECTION=ON` and refuses to package without them, the Flatpak fetches the same pinned files itself, and `packaging/package-selftest.js` runs both models in the unpacked package.

Desktop packages include `patchy-mcp` and the assembled `patchy-control` skill; the Windows package also carries the two legacy plug-in hosts `patchy-8bf-host32.exe` and `patchy-8bf-host64.exe` (docs/plugins.md) and the GEGL helper `patchy-gegl-host.exe` ([gegl-filters.md](gegl-filters.md#bundled-gegl)), which `build-release.bat` requires, stages and signs like the app.
Staging and resource paths are specified in [ai-control.md](ai-control.md). Each
desktop packaging script runs the installed connector's `--check` smoke test;
Windows signs both executables, the plug-in and GEGL hosts, and the installer with its helpers, and macOS deploys Qt for both. The Linux builder also writes the
signed Flatpak update repository ([packaging/linux/README.md](../packaging/linux/README.md))
and the AppImage ([appimage.md](appimage.md)).

The Linux builder (`release-linux.ps1`) also builds the aarch64 Flatpak in a Lima VM on the mac
build host (the `linux-arm64` entry of `hosts.local.json`), in parallel with the x86_64 build,
so the `linux` and `mac` targets share the mac. The linux build host signs both arches into one
repository and exports both bundles; the signed aarch64 bundle is then installed and
smoke-checked in the VM ([packaging/linux/README.md](../packaging/linux/README.md#aarch64)).
The aarch64 build runs no test suites: its checks are the sandboxed headless smoke check,
`patchy-mcp --check` and that install. The mac (arm64) and Linux x86_64 suites cover its code.
Last, it runs `scripts/release/make-linux-scanner-sources.ps1`, which writes
`build\package\PatchyLinuxScannerSources.zip`: the source of the sane-backends and libgphoto2
the Flatpak carries, read from the manifest and uploaded with the release
([legal-licensing.md](legal-licensing.md#scanner-and-camera-libraries-in-the-flatpak)).

`build\package` must never hold a previous version's files once a new build starts. The mac and Linux builders write versioned artifacts (`Patchy-<version>.dmg`, `Patchy-<version>.flatpak`, `Patchy-<version>-aarch64.flatpak`, `Patchy-<version>-x86_64.AppImage`); `publish-github-release.ps1` publishes this version's. Unversioned copies left by the retired rtsoft.com mirror uploads are deleted by `release-mac.ps1` and `release-linux.ps1` along with the old versioned artifacts, and the Windows packager deletes its own final-named outputs before rebuilding. An agent that builds packages by hand must do the same delete before reporting the folder as release-ready.

## Before the version bump

Rehearse the merged tree on the build hosts before changing the version. Each
toolchain can report different warnings, and the native UI suites exercise
platform-specific behavior. Land rehearsal fixes on main before packaging.

1. When the work for the release is merged, run `scripts\release\release-all-automated.bat
   rehearse` (unattended rules: [release-process-scripts.md](release-process-scripts.md)).
   It launches `rehearse-windows`, `rehearse-windows-arm64`, `rehearse-mac`,
   `rehearse-linux` and `warncheck-wasm`. Each rehearsal (`scripts\release\rehearse.ps1`)
   runs the warning check ([platform.md](platform.md#warning-verification)), then both full
   suites through `verify-remote.ps1 -SuitesOnly` with the expected-skip check, and reports
   both even when the first fails. Windows runs `opt-dev` on the first idle offload host,
   so this PC stays free. A launch of only these targets skips the metainfo preflight (the
   pending bump would fail it).
2. Wait with `scripts\release\watch-release.ps1`, here and for every later launch
   ([waiting rules](release-process-scripts.md#waiting-on-targets): a check-in at least
   every 25 minutes, never one hand-written wait as the only wake-up). Judge each target by
   its `.exit` marker and the summary at the end of
   `build\release-logs\<target>.log`; the suites log is
   `build\release-logs\rehearse-<target>-suites.log`. Exit 75 means a host was busy or
   locked: rerun that target alone.
3. Fix on main and rerun just the failing targets. A warning check reruns incrementally
   (minutes); `warncheck-<target>` alone checks a fix without the suites. The first
   warning check on a host builds everything (the web app takes about an hour on the wasm
   host), so run `release-all-automated.bat warncheck` ahead of time when a host is new.
4. Install the expected-skip lists a host does not have yet: the suites step writes a
   candidate list beside its log and prints the `copy` that installs it
   ([testing-skips.md](testing-skips.md#expected-skip-lists)). Review every skip first.
   Release day judges skips only where lists are installed.

The rehearsal does not replace the release run: packaging, signing, notarization, the
LTCG link, the MCP and package checks, the aarch64 Flatpak and the AppImage suites run only
then.

## Version bump checklist

When bumping the release version, update the version fields:

- `CMakeLists.txt` (`project(... VERSION x.y)`). The version reaches the code through the configure-time generated `patchy_version.hpp` (from `cmake/patchy_version.hpp.in`), not a target-wide define, so a bump recompiles only the handful of files that include it rather than all of `patchy_ui`.
- Keep `latest_version.json` at the last published version until the new GitHub release and its downloads are verified. Then update its per-platform `version` entries in a separate announcement commit: windows always, with its three installer keys ([auto-update.md](auto-update.md); the publish script prints them), and `windows-arm64` with the same version and its own `download_url` and installer keys (an x64 copy emulated on an ARM64 PC reads that entry first); macos/linux only when those artifacts ship. The `linux` entry also carries `appimage_url` and the three `appimage_install_*` keys for its one-click update (the publish script prints all four; [auto-update.md](auto-update.md)). Pushing this manifest to main announces the update independently of release publication, so it deliberately differs from an unpublished build. The same commit carries `packaging/update_info.json` from `scripts\release\write-update-info.ps1` (the update prompt's release notes; step 6 below).
- A `<release>` with a short `<description>` in `packaging/linux/com.rtsoft.patchy.metainfo.xml`,
  then `python scripts\release\check-metainfo.py --fix`: it repoints the metainfo's screenshot
  URLs at `v<version>` when `docs/images/screenshots/` changed since the tag they pin, and
  must end in `passed` ([packaging/linux/README.md](../packaging/linux/README.md)).
- The latest-release line in `README.md`'s Download section, with the published
  version and release date matching the newest "What's New" entry. A release never changes
  the Download table's experimental Intel Mac row: it names the Intel DMG's own version
  ([platform.md](platform.md#intel-mac-test-build)).
- A new top entry under `README.md`'s "What's New" section for that version,
  dated with the release date and summarizing the user-visible changes.
- Keep only the newest release entry in `README.md`. After adding the new
  entry, move the previous one to the top of
  `RELEASE-HISTORY.md` (as a `##` heading), preserving its date, wording, order, and author credits.
  Keep the `[Older releases](RELEASE-HISTORY.md)` link immediately after the
  README entry. `RELEASE-HISTORY.md` stays newest-first and must not duplicate
  the release still shown in the README.
  Keep the heading form `### <version> - <Month d, yyyy>`: `write-update-info.ps1` reads the
  new entry from it at announcement time (step 6 below).
- The contributor credits (`src/ui/app_credits.cpp`, mirrored in the README's
  "Incredible people" line): run `python scripts/dev/update-contributors.py`,
  which recounts everyone's points from GitHub and rewrites both (see "What's
  New author credits" below).

## What's New author credits

Always credit the correct author on each "What's New" bullet, including entries
moved to `RELEASE-HISTORY.md`. Seth is the default and is left uncredited; any
feature or fix contributed by someone else must name them with a GitHub handle
link like `([@handle](https://github.com/handle))`. Check `git log`'s author for
the commits behind each bullet (e.g. `git log --format='%an %s'`) rather than
assuming, and when one bullet mixes work from more than one person, credit the
specific clause that person wrote (see the existing 0.10/0.12 entries in
`RELEASE-HISTORY.md` for the mid-bullet style).

Every version bump also refreshes the contributor credits with
`python scripts/dev/update-contributors.py` (it reads GitHub through `gh` and
posts nothing; `--dry-run` prints the table, `--check` exits 1 when a file is
out of date). It rewrites `kContributors` (`src/ui/app_credits.cpp`) and the
README's "Incredible people" line under Credits in one go, so never edit either
by hand:

- **Points.** One for each merged pull request a person authored and one for
  each issue they opened that was accepted: closed as completed, or still open
  with the `fixed in main` label (so run it after this release's issues are
  labeled). Issues closed as not planned or labeled `wontfix`, `duplicate` or
  `invalid` do not count; neither do Seth and bots. A pull request landed by
  hand counts once GitHub shows it merged (the push does that for a `--no-ff`
  merge, [pr-review.md](pr-review.md)).
- **Order.** Most points first. Equal points keep the order the list already
  has; a newcomer goes after them, earliest first contribution first, so a
  rerun with the same GitHub data changes nothing.
- **Display.** Each credit is `handle (N)`: the GitHub handle linked to
  `https://github.com/<handle>`, never the person's real or display name (they
  may not want it broadcast), then the points as plain text.
- **Kept entries.** Someone already credited whose contributions GitHub no
  longer lists (a deleted account) stays with the count the file has; the
  script prints a note for each.

The list feeds only the About dialog (the start panel shows no contributors).
Its `splashContributors` check in `tests/ui/app_shell_tests_language_chrome.cpp`
(`ui_about_dialog_shows_labeled_external_links`) parses the rendered list for
the `handle (N)` form and the descending order, so new entries need no test
edit.

## Build and upload order

Before publishing, run both full native suites and the full
`tests/mcp_client_tests.py` suite on Windows, macOS, and Linux. Repeat the MCP
suite against each staged desktop package, including inside the Flatpak sandbox;
install the current user bundle and run `tests/flatpak_mcp_tests.py` on the Linux host to verify attachment between
separate app and connector sandboxes using their default endpoint.
For the AppImage, run `make-appimage.sh --tests` (both full suites on its gcc-12 / Qt 6.8.3
toolchain), `appimage/test-appimage.sh` on the built file, the MCP suite through the
AppImage, and `tests/appimage_mcp_tests.py` (attach across two FUSE launches) ([appimage.md](appimage.md), "Testing").
The packagers' `--check` smoke tests do not cover the full protocol or attachment
lifecycle. Use isolated offscreen workspaces and run test processes sequentially
on each machine. See [testing.md](testing.md) for the client dependency and commands.
WebAssembly does not ship `patchy-mcp`; build the web app and run the full wasm
core suite. The `wasm` builder does both on the remote wasm host ([release-wasm.md](release-wasm.md#remote-web-build)).

The `verify-windows`, `verify-mac` and `verify-linux` targets of `release-all-automated.bat`
run all of the above after the builders (scripts in `scripts\release`: `verify-windows.ps1`;
`verify-remote.ps1 -Target mac|linux`, which runs the full suites through `remote-build.ps1`
and then pipes `verify-mac.sh` / `verify-linux.sh` to the host). Each reads the version from
`CMakeLists.txt`, logs to `build\release-logs\verify-<target>*.log` with `.exit` markers,
and passes only with exit 0, no `[FAIL]` and, on the hosts, the script's closing
`ALL ... RELEASE CHECKS PASSED` line. The suite steps also print each suite's `[SUMMARY]`
and skip count and fail on a skipped test missing from that host's untracked expected-skip
list, `local-test-fixtures\expected-skips\<host>-<suite>.txt`; a host without a list gets its
skips printed and a candidate list beside the log to review and install
([testing-skips.md](testing-skips.md#expected-skip-lists)). `verify-linux.sh` installs the Flatpak bundle for the
host's user, and stops (never deletes) when a `PatchyMcp-*` endpoint is left in
`/run/user/<uid>/app/com.rtsoft.patchy`: check nothing listens on it, then remove it by hand.
Skips for a re-verification after a narrow change: `verify-windows.ps1 -SkipCore` /
`-SkipUi`, `verify-remote.ps1 -SkipSuites`. `-SkipSuites` runs the checks from the tree already on the host: after a
test or script fix, push it first with `remote-build.ps1 -Target mac|linux -SkipTests -BuildTarget
patchy,patchy-mcp` (linux: `patchy`, whose build writes the connector script; no work when only tests
changed). On linux it also reruns the AppImage suites. `verify-windows-arm64` checks the ARM64
package on the ARM64 host (next section).

**A second Linux host shortens `verify-linux`.** The AppImage toolchain suites need no
package, only the source and their container, and they are the longest part of
`verify-linux.sh`. With an optional `linux-appimage-tests` entry in `hosts.local.json`
([building.md](building.md#remote-build-machinery)), `verify-remote.ps1 -Target linux` starts
them on that host first, beside the full suites and the checks on the linux build host
(`scripts\release\appimage-suites.ps1`), and passes `--appimage-suites-elsewhere` to
`verify-linux.sh`. Their log is `build\release-logs\verify-linux-appimage-suites.log` with its
own `.exit` marker, and the target passes only when it passes too. The second host is used
only when it answers over ssh, runs no build or suite and its build lock is free; otherwise
`verify-linux.log` says why and the suites run last on the build host, as without the entry.
A second host that gives no verdict (switched off during the run, its image build or compile
stopped before the suites) has them rerun on the build host, with its own output kept as
`verify-linux-appimage-suites-second-host.log`; a failed or crashed test is never rerun
elsewhere. `scripts\release\appimage-suites.test.ps1` is the self-test (a few seconds, no host
needed; run it under Windows PowerShell 5.1 and pwsh 7 after a change).

### Windows ARM64 packages

The `windows` builder (`build-release.bat` with no argument) packages x64 and then Windows
ARM64 from the same tree and version: `PatchyWindowsArm64Installer.exe` and
`PatchyWindowsArm64NoInstaller.zip` (permanent names, beside the unchanged x64 ones). ARM64 is
cross-compiled with `windows-arm64-cross-release` (setup in [building.md](building.md#windows-arm64-cross-builds)),
signed like x64, staged in `build\package\staging-arm64`, and checked by
`verify-windows-package.ps1 -Arch arm64`, which on an x64 PC skips the two steps that run its
executables (the headless smoke check and `patchy-mcp --check` are skipped too). A failure
in the ARM64 half fails the builder after the x64 packages are already built and verified.
A failed signature (the token's smart card error 0x8010001F) is retried twice, 15 s apart, but
only once a file has signed in that run (the x64 half counts for the ARM64 half), so a wrong
PIN is never resent. A failure on the run's very first signature is not retried: rerun the
builder once.
`verify-windows-arm64` (`verify-remote.ps1 -Target windows-arm64`) runs both full suites from
a native `windows-arm64-opt-dev` build on the `windows-arm64` host (an LTCG link may not fit
its 16 GB), then copies the two packages there and runs `verify-windows-package.ps1 -Arch
arm64 -RequireRun -NoDesktop` (package self-test and connector check included; the wizard
step already ran here). The plug-in hosts stay x86 and x64 in the ARM64 package. ARM64 has
no PDF import (no qtpdf for ARM64 in Qt 6.8.3), so its `licenses\qt` has no qtpdf notice.
The installer refuses to run on an x64 or x86 PC (`PatchyArchitecture.txt` in its payload,
[packaging/windows/README.md](../packaging/windows/README.md)).

### Release order

Keep building, publishing, and announcing in this order:

1. Bump the build version and finalize the README (the Windows zip/installer embed it). Leave `latest_version.json` at the last published version.
2. Run `scripts\release\release-all.bat` and the required tests above (the `verify-*` targets). The four builders produce Windows, macOS, Linux, and the web build, deleting previous artifacts first.
3. Commit the exact tree used for the verified packages. This is the build commit the release tag must name.
4. Stop until Seth explicitly says to publish (asking to do or continue the release is not that). Then run `scripts\release\upload-to-rtsoft.bat` for the Flatpak repository and web site (`upload-to-rtsoft.bat desktop`, target `upload-desktop`, when the release ships no new web build: it leaves the web site alone instead of uploading the previous build again), then push the build commit to `origin/main`.
5. Run `scripts\release\publish-github-release.bat` ([release-process-github.md](release-process-github.md)). Verify that the release is public and its download URLs serve the new artifacts.
6. Update the shipped platforms in `latest_version.json` (windows: the installer keys too) and run `scripts\release\write-update-info.ps1 -Version <version>`, which adds that version's README entry to `packaging/update_info.json` (the update prompt's notes, the 10 newest releases; [auto-update.md](auto-update.md#release-notes-in-the-prompt)) and fails the step if the entry or the file is not readable. Commit both files together and push that announcement separately. No package rebuild is needed for this manifest-only follow-up; the tag stays on the build commit. `packaging/update_info.json`'s path and keys are permanent (copies from 1.51 on read them); `ui_update_info_committed_file_is_valid` fails while its newest entry differs from `latest_version.json`.

Never announce first: during the draft upload, `latest/download` still resolves to the previous public release. An early manifest push can offer the new version while its download is still the old file.

## Release safety checks

These checks keep a broken build from looking like a shipped one. Keep every escape hatch explicit and opt-in, and keep the safe behavior the default.

- **License files travel with the package.** Compare `LICENSE` and `NOTICE-THIRD-PARTY.md` against the release checkout in the unpacked Windows ZIP, mounted macOS disk image, Flatpak and AppImage staging trees, and staged web site. The Windows installer carries the same ZIP. The web site also carries the libheif license, Windows and macOS carry the Qt module notices (`licenses/qt/*.spdx`) from their target kits, and the macOS bundle carries the license from its LLVM OpenMP build.

- **Signing is mandatory.** `packaging/macos/make-dmg.sh` errors under `PATCHY_REQUIRE_SIGNING=1` (set by `scripts\remote\release-mac.ps1`) and requires `spctl` to report `source=Notarized Developer ID` on the finished dmg; `build-release.bat`'s `:SignFile` errors unless `PATCHY_ALLOW_UNSIGNED=1` is set for a deliberately unsigned local build. A missing `~/.patchy-release-env` (mac) or `RT_PROJECTS` (Windows) is a failure, not a "signing skipped" line. The `stapler validate` hang to avoid is in [packaging/macos/README.md](../packaging/macos/README.md).
- **Uploads are verified.** The Flatpak repository goes through `scripts\release\upload-one-file.bat` (`upload-flatpak-repo-to-rtsoft.bat`), which fails on a bad `scp` and then compares the local SHA-256 against one the server computes over what landed; `upload-to-rtsoft.bat` collects failures and ends with a named summary and a non-zero exit. Never call `scp` or `%RT_PROJECTS%\UploadFileToRTsoftSSH.bat` directly for a release artifact. (`upload-wasm-to-rtsoft.bat` does its own multi-file transfer plus a live COOP/COEP header check, which is why it stays separate.) Every upload script takes the server account from `upload-target.bat` (the `upload` entry of `scripts/remote/hosts.local.json`), never from the script itself.
- **Packages must run headless.** Run the staged application with `--headless --run-script` and require the smoke script's closing `[done]`. On Windows x64, `build-release.bat` copies both `qwindows.dll` and `qoffscreen.dll` before `:HeadlessSmokeCheck`. The ARM64 package runs its executable checks on its native host. On macOS, `make-dmg.sh` adds `libqoffscreen.dylib` after `macdeployqt`. The Flatpak builder runs the staged app with `flatpak-builder --run`. The AppImage builder tests inside the 22.04 container and again on the host through FUSE ([appimage.md](appimage.md)). After packaging, `verify-linux` runs the full native suites in the Flatpak SDK and exercises the installed Flatpak, including OCR, the MCP suite and attachment across two sandboxes.

- **The Linux package compiles report their warnings.** The tree check's `warnings printed by this build` line in `linux.log` covers only that dev build. After the AppImage, `release-linux.ps1` prints `== warning lines in the flatpak package build: N ==` and the same for `appimage` (from `build/release-<name>-build.log` on the host, counted as the warning check counts, minus linuxdeploy's own `WARNING:` lines), with the lines. Both must read 0, or every listed line must be the packaging tools' own; the builder does not fail on them. The aarch64 Flatpak's compile is not counted.

- **The Linux metainfo describes the release.** `release-all.bat`, `release-all-automated.bat`, `release-linux.ps1` and `publish-github-release.ps1` run `scripts\release\check-metainfo.py` (Python 3 on PATH) and stop when a screenshot URL pins a tag whose image differs from the tree's, pins a tag that does not exist, declares a wrong size, or when the version has no `<release>` entry. An older tag is valid while its screenshots match the tree. If changed screenshots already name the next tag, check with `--version <next-version>` before the bump and run `--fix` at the bump. A backfill (`-Target`) skips it.

- **Verify the finished Windows packages.** After signing, `build-release.bat` runs `scripts\release\verify-windows-package.ps1`: it unpacks the installer without running it, runs the wizard in `-SmokeTest` mode, checks that every zip entry name uses forward slashes (issue 651: backslashes unpack flat on Linux) and the zip against its manifest, requires every DLL import to be in the package or part of Windows (System32 copies of Qt and the MSVC runtime do not count), and runs `packaging\package-selftest.js` on the unpacked `patchy.exe`. A failing package is moved to `build\package\rejected`. Details in [packaging/windows/README.md](../packaging/windows/README.md). It does not click through the wizard, so after a change to the installer script, run the built installer by hand before publishing.

- **Desktop packages open PDFs** (all but Windows ARM64, which has no Qt PDF). `build-release.bat` configures x64 with `-DPATCHY_REQUIRE_PDF_IMPORT=ON`, `make-dmg.sh` refuses a tree built without Qt PDF, and `verify-mac.sh` runs `packaging/package-selftest.js` in the mounted dmg as `verify-windows-package.ps1` does in the unpacked package ([building.md](building.md#macos-and-linux)).
- **The downloadable text recognition engine runs in every package.** `verify-windows-package.ps1`, `verify-mac.sh` and `verify-linux.sh` (the installed Flatpak and the AppImage) run `packaging/ocr-models-check.js` twice: with an empty models folder the engine must be listed as a download, and with the host's staged models (`.deps/ai-models`) it must read text the script draws ([ocr-engines.md](ocr-engines.md#pp-ocr)). A mac or Linux host without the staged models fails the check; the Windows step prints `SKIP`. The download itself is covered by the opt-in network tests there, run on every platform when the file list, the links or the downloader change.

After any upload, the claim "it shipped" needs evidence: the helper's `Verified <name> (sha256 ...)` line, or `curl -sI` against the public URL.

Do not say a release was created unless the release preset build completed successfully.
