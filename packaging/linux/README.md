# Linux packaging (Flatpak)

Patchy ships on Linux as a Flatpak (this page) and as an AppImage
(`make-appimage.sh` and `appimage/`, documented in
[docs/appimage.md](../../docs/appimage.md)). The Flatpak comes in two forms built from the same signed commit by
`make-flatpak.sh` (driven from Windows by `scripts/remote/release-linux.ps1`):

- **The repository** at `https://rtsoft.com/flatpak/repo/`, with
  `https://rtsoft.com/flatpak/com.rtsoft.patchy.flatpakref` and `patchy.flatpakrepo`
  beside it. This is what `flatpak update` and the software centers read (GitHub issue
  28). `build/package/Patchy-<version>-flatpak-repo.tar` holds all three;
  `scripts\release\upload-flatpak-repo-to-rtsoft.bat` installs it on the server.
- **The single-file bundles** `build/package/Patchy-<version>.flatpak` (x86_64) and
  `Patchy-<version>-aarch64.flatpak`, published as `PatchyLinux.flatpak` and
  `PatchyLinuxArm64.flatpak` on GitHub Releases. Each carries the
  repository URL and public key (`--repo-url`, `--gpg-keys`), so a bundle install gets
  the repository as its origin and updates like a repository install.

The repository holds both arches (since 1.27), so the one flatpakref installs the right
build on x86_64 and on 64-bit ARM ([aarch64](#aarch64)).

Install commands, all per user (no root, no polkit prompt; GitHub issue 14):

    flatpak install --user https://rtsoft.com/flatpak/com.rtsoft.patchy.flatpakref
    curl -L -o /tmp/PatchyLinux.flatpak <bundle url> && flatpak install --user /tmp/PatchyLinux.flatpak
    flatpak update --user -y com.rtsoft.patchy

Keep `--user` on every documented command. Besides the root prompt, flatpak 1.14 fails
a command without it ("While opening repository") on a machine that has no system-wide
installation. `--user` stays the default (GitHub issue 14). Its cost: the runtime's
extensions (Mesa, VAAPI, codecs) are fetched again into the user installation even when the
system installation has them (GitHub issue 205), so the Linux install guide ([docs/install-linux.md](../../docs/install-linux.md)) offers `--system` as the
alternative for people who already use flatpak system-wide. The install commands leave out
`-y` so flatpak lists the download and asks first. Both installs add the Flathub remote themselves when the machine has none (the ref's
`RuntimeRepo`, the bundle's `--runtime-repo`) and pull `org.kde.Platform` from it. The
app's update dialog shows the `flatpak update` line (`show_update_available` in
`src/ui/main_window_files.cpp`, pinned by `ui_update_available_dialog_*` in
`tests/ui/app_shell_tests_updates_preferences.cpp`); an AppImage copy instead offers Update Now, which replaces the
`.AppImage` file when its folder is writable, and a download prompt otherwise
([docs/appimage.md](../../docs/appimage.md)).

1.05 (October 2026) is the first release that ships the repository.

## The repository

`build/flatpak-repo` on the build host collects every local build, so the published
repository is made fresh each time in `build/flatpak-publish`: `flatpak
build-commit-from` copies only the app ref of the build just made (no Debug ref) and
signs it, and `flatpak build-update-repo --generate-static-deltas` writes the signed
summary, the appstream branch and a from-scratch delta, so a first install is a few
large downloads instead of thousands of small ones. About 45 MB per release. Clients
need no commit history: an update only has to find a newer commit on the ref.

The upload unpacks the tar beside the live copy, checks that the signed summary is
there, swaps the `repo` directory in with two renames, then requires HTTP 200 from the
public `summary`, `summary.sig`, flatpakref and flatpakrepo URLs.

`site/.htaccess` is uploaded beside the repository on every release. It gives
`.flatpakref` and `.flatpakrepo` their MIME types (`application/vnd.flatpak.ref` and
`.repo`), which is what makes a clicked link open in a software center instead of
showing as text. flatpak itself ignores the type, so the upload only warns when it is
missing.

What each kind of install does once a release has shipped the repository (verified on
the linux build host with flatpak 1.14.6 in empty installations, October 2026):

| Install | Origin remote | `flatpak update` |
|---|---|---|
| flatpakref | `patchy`, GPG verified | updates |
| new bundle on a clean machine | `patchy-origin`, GPG verified | updates |
| new bundle over a 1.04 or older bundle | `patchy-origin` gains the URL but stays `no-gpg-verify` | updates, unverified |
| new bundle over a repository install | unchanged | updates |

Bundles before 1.05 have no origin URL and can only be replaced by a newer bundle
(their own update dialog printed a curl line for that). `flatpak install --or-update` with
the flatpakref fails with "already installed", so it is not a universal update command.

### Signing key (one-time, on the linux build host)

    gpg --batch --passphrase '' --quick-gen-key "Patchy Flatpak Repository" rsa4096 sign never
    gpg --list-secret-keys --with-colons | awk -F: '/^fpr:/ {print $10; exit}'
    echo 'export PATCHY_FLATPAK_GPG_KEY=<that fingerprint>' >> ~/.patchy-release-env

`release-linux.ps1` sources `~/.patchy-release-env` and sets
`PATCHY_REQUIRE_FLATPAK_REPO=1`, so a release without the key fails instead of shipping
a bundle that installs and then never updates. Run by hand without a key,
`make-flatpak.sh` builds an update-less bundle and says so. `PATCHY_FLATPAK_GPG_HOMEDIR`
points at a keyring outside `~/.gnupg`.

Back the secret key up off the host (`gpg --export-secret-keys --armor <fingerprint>`)
and never commit it. Every install pins the public key, so a lost key means every user
has to remove and re-add the remote.

### Testing the repository without publishing

Generate a throwaway key in a scratch `PATCHY_FLATPAK_GPG_HOMEDIR`, set
`PATCHY_FLATPAK_REPO_URL=http://127.0.0.1:<port>/repo/`, build, and serve
`build/flatpak-publish` with `python3 -m http.server`. Install into an empty
installation: point `FLATPAK_USER_DIR` and `FLATPAK_SYSTEM_DIR` at empty directories
and add `--sideload-repo=$HOME/.local/share/flatpak/repo` so the runtime is copied from
the host instead of downloaded. A second `build-commit-from --force --timestamp=NOW`
plus `build-update-repo` stands in for the next release.

## The manifest

`flatpak/com.rtsoft.patchy.yml`. Qt comes from the `org.kde.Platform` runtime and is
deliberately not vendored. The runtime is 6.12 (Qt 6.12.1 and GCC 16.2.0 in the SDK on January 1,
2027), while the native presets develop against Qt 6.8.3. Keep it on a branch that is not end-of-life:
6.8 and 6.9 went end-of-life in 2026, after which every `flatpak update` warned Patchy
users. Check with `flatpak remote-info
--user flathub org.kde.Platform//<branch>` (an "End-of-life" line) and after a bump
rerun the whole script and both full suites (`remote-build.ps1 -Target linux` builds
and tests inside the same SDK; see [docs/linux-testing.md](../../docs/linux-testing.md)).

`make-flatpak.sh` renders `build/flatpak-release-manifest.yml` from that source using
`scripts/release/prepare-flatpak-manifest.py`. The generated manifest has an absolute
source path and a fresh build-stamp token: packaging rebuilds the app module even
when its sources are unchanged, while dependency modules can retain their caches
(ONNX Runtime alone takes 12 to 27 minutes, so the token goes into the app's module only).
The committed manifest is never rewritten by packaging.

The manifest follows the layout of Flathub's
[style guide](https://docs.flathub.org/docs/for-app-authors/requirements#flatpak-builder-manifest-style-guide)
(its key order, a blank line between modules, lists indented) and has no comments: the reasons
are here. Apart from the `patchy` module's own source it takes no file from this repository, so
its modules build anywhere. `patchy_build_graph_tests` checks the layout, that rule and GEGL's
left-out operations.

- `separate-locales: false` keeps GEGL's catalogs in the app: the single-file bundle has no
  `.Locale` extension, and GEGL's filter names would be English there.
- `--filesystem=home` is the deliberate v1 choice (recents, CLI file arguments, and
  brush/palette folders behave like a desktop editor; file dialogs still go through
  the portal).
- The `onnxruntime` module builds the library behind Object Selection from source, without the
  usage reporting in Microsoft's packages
  ([Telemetry](../../docs/ai-selection-models.md#telemetry)); Flathub asks for source builds too.
  Its own dependencies are the `external-deps` files, at the addresses and versions of the
  tag's `cmake/deps.txt`: the build has no network, and ONNX Runtime looks there first and checks
  its SHA-1. A version bump replaces them all from the new tag's file (the CPU build needs only
  the ones listed; a missing one fails at configure with its name), plus
  `scripts/setup-ai-deps.*`, `cmake/patchy_ai.cmake` and the checks in
  [aarch64](#aarch64) and [ai-selection-models.md](../../docs/ai-selection-models.md#the-flatpaks-own-build).
  `FETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER` keeps it from linking the SDK's copies, which the
  finished app does not have. `post-install` lays the files out as Microsoft's package does, for
  `cmake/patchy_ai.cmake`, and the top `cleanup` removes that folder again: Patchy opens
  `/app/lib/libonnxruntime.so.1`. `libonnxruntime_providers_shared.so` only serves add-on GPU
  libraries, which Patchy never loads.
- The `sane-backends` and `libgphoto2` modules are for File > Import >
  From Scanner or Camera (docs/import-scanner.md), with the USB permission
  [below](#permissions): the runtime has neither library, and Patchy opens both at run time.
  SANE's own gphoto2 backend is off, since cameras go through libgphoto2 directly. They are
  GPL-2+ and LGPL-2.1+, so every release publishes their source as
  `PatchyLinuxScannerSources.zip` (`release-linux.ps1` runs
  `scripts/release/make-linux-scanner-sources.ps1`; docs/legal-licensing.md), and
  `upload-flatpak-repo-to-rtsoft.bat` puts it and `PatchyGeglSources.zip` beside the repository.
- The `babl` and `gegl` modules are Patchy's own GEGL (docs/gegl-filters.md, "Bundled GEGL"):
  keep their versions and checksums those of `scripts/dev/gegl/sources.lock`. The `shell` source
  removes the operations in `PATCHY_GEGL_DROPPED` (`scripts/dev/gegl/common.sh`) from GEGL's
  build lists and stops when a list does not name one; `make-flatpak.sh` refuses a package whose
  GEGL has one. The `cleanup` lists leave the operation modules the Windows bundle ships (GPL-3
  module included), never file loaders and savers, transforms, seamless clone or vector fill.
- `flatpak/gegl-SOURCES.txt` and `flatpak/scanner-SOURCES.txt` say what those modules are built
  from and where the source is published (docs/legal-licensing.md). The `patchy` module installs
  both, from its own source.
- The `patchy` module's `PATCHY_REQUIRE_*` options stop the build where a feature would
  otherwise be left out. Its two Object Selection models are pinned like
  `scripts/setup-ai-deps.sh`, in `ai-models-pinned`: the build clears `ai-models-download`
  (`cmake/patchy_ai.cmake`). Select Subject's `birefnet_lite_general_1024_int8.onnx` is left out
  while `PATCHY_ENABLE_SELECT_SUBJECT` is off; it comes back together with that option.
- `--share=network` exists for the update check, the download of Object Selection's High Quality
  model (into the app's data folder, which `flatpak uninstall --delete-data` removes) and network
  scanners. A `-DPATCHY_STORE_BUILD=ON` build
  has no update check and no preference for it (`update_checks_available()` in
  `src/ui/update_checker.cpp`); `PATCHY_NO_UPDATE_CHECK=1` does the same at run time.
- `--socket=pulseaudio` carries theme and script sounds (PipeWire serves the same
  socket). Without it every sound is silent. The KDE runtime ships `paplay`, `pacat` and
  `pw-cat`, not `aplay`; sounds play through `paplay` (`sound_effects.cpp`).
- HEIC needs nothing in the manifest: the runtime ships kimageformats' HEIF plugin and
  libheif, and its freedesktop 26.08 base declares `codecs-extra` (the HEVC decoder),
  which flatpak installs with the runtime for repository and bundle installs alike
  (verified October 2026: the committed `quadrants.heic` opens in a fresh install).
  Patchy bundles no HEVC code. The open-error hint in `heif_document_io_linux.cpp` names
  `org.freedesktop.Platform.codecs-extra//26.08-extra` and must follow the runtime's
  base version.
- The source is `type: dir`, skipping build output and root `test-artifacts` (Unix
  sockets left by interrupted MCP tests are not a packaging input).

`com.rtsoft.patchy.desktop`, `com.rtsoft.patchy.metainfo.xml`, `icons/hicolor/*` and the
mime package `com.rtsoft.patchy.mime.xml` (the `.patchyscript` type
`application/x-patchyscript`, installed as `share/mime/packages/com.rtsoft.patchy.xml`:
Flatpak exports only app-id-named packages; [scripting-packages.md](../../docs/scripting-packages.md#double-click-install)) are
installed by CMake's `UNIX AND NOT APPLE` rules (binary in `bin/`, resources under
`share/patchy/`, licenses under `share/licenses/com.rtsoft.patchy`). The PNG icons and
scalable SVG share the folded source artwork; regenerate with
`scripts/dev/generate-branding.py` (see [branding](../branding/README.md)). Each version
bump adds a metainfo `<release>` with a short `<description>` (docs/release-process.md).
The metainfo screenshots are raw GitHub URLs at a release tag, so they keep resolving. They
are the README captures in `docs/images/screenshots/` (`scripts/make-readme-screenshots.ps1`);
when they are regenerated, the URLs must move to the next release's tag so the listing (software
centers, the AppImage catalog, Flathub) shows the shipping UI once that tag exists.
`python scripts/release/check-metainfo.py` fails when a pinned tag's image differs from the
tree's, when a pin names no tag, when `width`/`height` disagree with the PNG, or when the
`<release>` entry for the version is missing; `--fix` repoints every pin at `v<version>` and
corrects the sizes, and `--version 1.NN` names the next release before `CMakeLists.txt` is
bumped. `release-all.bat`, `release-all-automated.bat`, `release-linux.ps1` and
`publish-github-release.ps1` run it and stop on a failure. Unchanged screenshots can
keep their existing tag. After pinning changed screenshots to a future tag, pass the
intended version with `--version` until the project version matches.
`make-flatpak.sh` fails when the exported desktop file or the metainfo does not pass the
host's `desktop-file-validate` or `appstreamcli validate --no-net` (each skipped with a note
when not installed). The AppImage ships a copy of the desktop file without the Desktop
Entry 1.5 `SingleMainWindow` key ([docs/appimage.md](../../docs/appimage.md)).

Launcher search words are the desktop file's `Keywords` lines and the metainfo's
`<keywords>`, one list per shipped language. A launcher reads only the `Keywords[xx]` list
of its own language (GLib uses the untranslated line only when the language has none), so
each translated list is that language's words followed by every word of the untranslated
line. The metainfo holds the same words apart: untranslated `<keyword>` elements, then
`<keyword xml:lang="xx">` for each language's own words. No product names in either
("PSD" is the file format). `ui_linux_desktop_keywords_match_the_metainfo` fails when the
two files disagree or a `GenericName` language has no keywords.

## Permissions

The permissions are the ones Flathub's reviewers accept for an app like this, so the package
users have already runs under them.

- **USB scanners and cameras:** `--device=dri`, `--device=usb` and
  `--device-if=all:!has-usb-device`. Flatpak 1.19 and later give the sandbox the GPU and the USB
  bus only. Every older one gives all devices, as `--device=all` did, so scanners keep working:
  before 1.17 it does not know conditions and reads the plain `all` recorded beside them (run on
  1.14.6 and 1.15.91), and 1.17 and 1.18 get a negated condition wrong (run on 1.18.1; fixed in
  1.19.0, `flatpak_permission_compute_allowed`). Patchy itself uses no GPU API (CPU compositor, raster Qt windows);
  `dri` is for Mesa and the runtime's GL extensions.
- **Printing:** `--socket=cups`. Qt's CUPS plug-in (in the runtime) then talks to the host's
  print service through its socket. Without it, printing worked only because `--share=network`
  lets the plug-in reach `localhost:631`, which a host whose CUPS listens on the socket alone
  does not answer.
- **Building needs Flathub's builder.** `--device-if` is an unknown option before Flatpak 1.17
  and stops an older `flatpak-builder`, so `make-flatpak.sh` uses the `org.flatpak.Builder`
  Flatpak, which carries a current Flatpak of its own. It still asks the host's Flatpak to run
  each build step, and its `--run` passes the permissions along too, which an older host refuses
  (`Unknown device type usb`): the script's checks run through `flatpak build` instead, on the
  Platform runtime users have rather than the SDK. `make-flatpak.sh` refuses a package whose
  recorded devices lack any of the four names.
- **A build that was stopped** can leave its `rofiles-fuse` folder mounted. The next one then ends
  with `fusermount: failed to access mountpoint ... Permission denied`, which also clears the
  mount: start it again.
- `flatpak run --user --command=flatpak-builder-lint org.flatpak.Builder manifest
  packaging/linux/flatpak/com.rtsoft.patchy.yml` is Flathub's linter.

## Qt PDF

The KDE runtime carries Qt PDF since 6.12: it builds qtwebengine with Qt PDF itself, against its
own Qt, and ships the library, its SPDX document (`/usr/lib/sbom/qtpdf-<version>.spdx`) and the
license texts (`/usr/share/licenses/flatpak-kde-runtime/qtwebengine/`). The package therefore
carries no copy, and a runtime update brings Qt PDF's fixes with it. qtwebengine has its own
version numbers there (6.140.1 beside Qt 6.12.1). On 6.11 Patchy took `libQt6Pdf` from Flathub's
`io.qt.qtwebengine.BaseApp`, which has no 6.12 branch.

Patchy is configured with `-DPATCHY_REQUIRE_PDF_IMPORT=ON`, so a runtime without Qt PDF fails the
build; `make-flatpak.sh` also refuses an SDK without it before the long build, a package that
holds its own `libQt6Pdf`, and one whose libraries do not all resolve in the sandbox (`ldd`), and
runs `packaging/package-selftest.js` there (a PDF written and opened). `verify-linux.sh` runs the
self-test in the installed Flatpak and `linux-arm64-vm.sh verify` in the installed aarch64 bundle.

## Qt's translations

Patchy ships Qt's own dialog strings (`qtbase_<code>.qm`) beside its catalogs, copied from the
SDK, so a language picked in Patchy works whatever the system's language is. Since 6.12 the
runtime keeps those files in its Locale extension, `/usr/translations` holds only links to them,
and Flatpak installs the extension for the machine's own languages: a build host set to English
has none of ours, and CMake then leaves them out with a status line. `flatpak-sdk.sh` refuses such
an SDK and prints the `flatpak update --subpath=... org.kde.Sdk.Locale` command that adds them
(about 550 MB installed for the SDK), and `make-flatpak.sh` refuses a package with a
`patchy_<code>.qm` that has no `qtbase_<code>.qm`. On 6.11 they were ordinary files of the SDK.
The manifest sets `PATCHY_REQUIRE_QT_TRANSLATIONS=ON`, so any other build host that lacks one stops
at configure and names the language. Flathub's builders have them all (read in its build scripts
and Flatpak's source, January 2027, not yet seen in a build log): they run with `LANG=C.UTF-8` and
no language setting, and Flatpak then installs a Locale extension whole.

## aarch64

The same manifest builds for aarch64 (everything is built from source or comes from the arch's
KDE runtime; ONNX Runtime adds Arm's KleidiAI kernels there). It needs a native aarch64 Linux
host: compiling under QEMU on x86_64 is far too slow. The build host is an
Ubuntu 24.04 aarch64 VM (Lima, Apple Virtualization) on `<mac-build-host>`, named by the
`linux-arm64` entry of `scripts/remote/hosts.local.json` (`ssh`, `lima`: the VM, `limactl`).

How a release makes it (`scripts/remote/release-linux.ps1`):

1. In parallel with the x86_64 build, the release script pushes a snapshot to the mac's
   `~/patchy.git` (`refs/snapshots/linux-arm64`) and runs that snapshot's
   `scripts/remote/linux-arm64-vm.sh build` on the mac: it starts the VM if needed, checks
   the snapshot out in the VM's own `~/patchy/src` (the bare repo is mounted read-only at
   the same path) and runs `make-flatpak.sh` with no signing key and
   `PATCHY_FLATPAK_JOBS=$(nproc)`. That build runs the sandboxed headless smoke check,
   `patchy-mcp --check` and the package self-test ([Qt PDF](#qt-pdf)), then writes the
   unsigned `Patchy-<version>-aarch64.flatpak`.
2. The unsigned bundle goes to the linux build host's `build/flatpak-import/`, and
   `make-flatpak.sh` there runs with
   `PATCHY_FLATPAK_IMPORT_BUNDLES=aarch64=<path>`: it imports the bundle into
   `build/flatpak-repo` (`flatpak build-import-bundle`), commits both arches' app refs into
   the fresh signed publish repository, and exports a signed bundle per arch. Only this
   run's arches are published, never a stale aarch64 ref left by an earlier run. The
   signing key never leaves the linux build host.
3. `linux-arm64-vm.sh verify` installs the signed aarch64 bundle in the VM, checks that its
   origin carries the repository URL, and runs the GEGL smoke script, the package self-test
   (PDF opening included) and `patchy-mcp --check` again.

Every bundled ELF must have LOAD segments aligned to at least 0x4000: Raspberry Pi OS on the
Pi 5 and Asahi Linux run 16K-page kernels, which cannot map a library aligned for 4K pages.
The KDE SDK's toolchain aligns to 64K, ONNX Runtime built with it included (checked January
2027 with `readelf -lW`); recheck after a runtime bump. Tested by hand on a
Raspberry Pi 5 (Raspberry Pi OS 13, 16K pages): GEGL, Object Selection and the MCP connector
work.

VM setup (one time, on the mac; no Homebrew, so nothing the mac release uses changes):

    mkdir -p ~/.patchy-tools/lima && curl -fsSL <lima release tarball for Darwin-arm64> | tar -xz -C ~/.patchy-tools/lima
    ~/.patchy-tools/lima/bin/limactl create --tty=false --name=patchy-linux-arm64 vm.yaml
    ~/.patchy-tools/lima/bin/limactl start --tty=false patchy-linux-arm64

with `vm.yaml` holding `base: template:ubuntu-24.04`, `vmType: vz`, `cpus: 8`,
`memory: 24GiB`, `disk: 150GiB`, `mountType: virtiofs`, and `mounts:` with only
`location: "~/patchy.git"`, `writable: false`. Inside the VM
(`limactl shell patchy-linux-arm64`): `sudo apt-get install -y flatpak ostree
git python3 python3-yaml desktop-file-utils appstream binutils`, then the Flathub remote,
`org.kde.Sdk//<version>`, `org.kde.Platform//<version>` and `org.flatpak.Builder` as in the
`make-flatpak.sh` header. A runtime bump needs the new SDK in the VM too.

## Sandbox notes

Known Wayland caveats (accepted for v1): a second launch raises the running window
but compositors may only flash the taskbar entry instead of stealing focus (no
xdg-activation token), and clipboard content set by Patchy vanishes when the app
exits (no clipboard manager in the sandbox). `--socket=fallback-x11` lets users force
`QT_QPA_PLATFORM=xcb` if a Wayland quirk bites.

Headless runs need no `--env`: `flatpak run com.rtsoft.patchy --headless --run-script
/path/to/script.js --script-output /path/to/out.txt` selects Qt's offscreen platform
inside the sandbox (the runtime ships the plugin), and `--filesystem=home` covers the
script, the output file, and the documents it opens. Offscreen startup disables the
process's desktop D-Bus connection so Qt's portal appearance query cannot delay a
headless command or MCP client disconnect; Qt then prints one "portal.Settings.ReadAll
failed" line for it, which is expected. The default MCP socket lives in
`$XDG_RUNTIME_DIR/app/$FLATPAK_ID`, shared by separate app and connector sandboxes. It
retains per-user socket permissions; the private `/tmp` in each invocation cannot
support this attachment. `make-flatpak.sh` runs the headless command inside the built
sandbox (`flatpak build`, nothing installed) before anything is exported and
fails unless the script output ends in `[done]`.

`/app/bin/patchy-mcp` is a two-line script that runs `/app/bin/patchy --mcp-connector`
(docs/ai-control.md), so `flatpak run --command=patchy-mcp com.rtsoft.patchy` starts the
connector with no second binary in the package.

Running `tests/mcp_client_tests.py` inside the sandbox (the release check: `flatpak run
--user --devel --command=bash com.rtsoft.patchy -c 'cd ~/patchy/src &&
.deps/mcp-client-flatpak/bin/python tests/mcp_client_tests.py /app/bin/patchy-mcp'`)
needs a virtualenv made by the SDK's own Python. The host's `.deps/mcp-client` targets
the host Python and fails there with `No module named 'mcp'` once the versions differ
(6.12 ships Python 3.14). Create it once per runtime bump from the same sandbox shell:
`python3 -m venv .deps/mcp-client-flatpak && .deps/mcp-client-flatpak/bin/python -m pip
install 'mcp>=1.26,<2'`. `tests/flatpak_mcp_tests.py` runs on the host and keeps using
`.deps/mcp-client`.

The Patchy Flatpak installed on the linux build host is a manual test install and the
release flow never refreshes it. To test the shipped bundle there, reinstall it first:
`flatpak install --user -y --reinstall --bundle build/package/Patchy-<version>.flatpak`,
then `flatpak run --user com.rtsoft.patchy --headless --run-script ...`.
