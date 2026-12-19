#!/usr/bin/env bash
# Builds the Linux Flatpak artifacts in build/package:
#   Patchy-<version>.flatpak               the single-file bundle
#   Patchy-<version>-flatpak-repo.tar      the signed repository users update from
#   Patchy-<version>-<arch>.flatpak        the bundle of each imported arch (below), and of
#                                          a build on a non-x86_64 host
# PATCHY_FLATPAK_IMPORT_BUNDLES="aarch64=<path> ..." adds other arches built elsewhere (an
# unsigned bundle from make-flatpak.sh on that arch) to the signed repository, so one
# repository and one flatpakref serve every arch (packaging/linux/README.md, "aarch64").
# PATCHY_FLATPAK_JOBS overrides the build's job count, else PATCHY_BUILD_JOBS from
# ~/.patchy-build-env (default: every core but four).
# Prerequisites (one-time):
#   sudo apt-get install -y flatpak flatpak-builder ostree
#   flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
#   flatpak install --user -y flathub org.kde.Platform//6.11 org.kde.Sdk//6.11 io.qt.qtwebengine.BaseApp//6.11
#   (the base app supplies Qt PDF: README.md here, "Qt PDF")
# The repository needs a GPG signing key (one-time setup in README.md here), named by
# PATCHY_FLATPAK_GPG_KEY (PATCHY_FLATPAK_GPG_HOMEDIR for a keyring outside ~/.gnupg).
# Without a key only an update-less bundle is built; PATCHY_REQUIRE_FLATPAK_REPO=1, which
# scripts/remote/release-linux.ps1 sets, turns that into an error so a release can never
# ship a bundle whose installs do not update.
# PATCHY_FLATPAK_REPO_URL overrides the published repository URL (local testing).
set -euo pipefail
cd "$(dirname "$0")"

APP_ID=com.rtsoft.patchy
# Absolute and checked: the rm -rf lines below build on it (AGENTS.md, destructive deletes).
ROOT=$(cd ../.. && pwd)
[ -n "$ROOT" ] && [ -f "$ROOT/CMakeLists.txt" ] || { echo "ERROR: could not find the repository root" >&2; exit 1; }
BUILD_DIR="$ROOT/build/flatpak"
REPO_DIR="$ROOT/build/flatpak-repo"
PACKAGE_DIR="$ROOT/build/package"
PUBLISH_DIR="$ROOT/build/flatpak-publish"
REPO_URL="${PATCHY_FLATPAK_REPO_URL:-https://rtsoft.com/flatpak/repo/}"
FLATHUB_REPO=https://dl.flathub.org/repo/flathub.flatpakrepo
GPG_KEY="${PATCHY_FLATPAK_GPG_KEY:-}"
GPG_HOMEDIR_ARGS=()
GPG_CLI_ARGS=()
if [ -n "${PATCHY_FLATPAK_GPG_HOMEDIR:-}" ]; then
  GPG_HOMEDIR_ARGS=(--gpg-homedir="$PATCHY_FLATPAK_GPG_HOMEDIR")
  GPG_CLI_ARGS=(--homedir "$PATCHY_FLATPAK_GPG_HOMEDIR")
fi
if [ -z "$GPG_KEY" ] && [ "${PATCHY_REQUIRE_FLATPAK_REPO:-0}" = "1" ]; then
  echo "ERROR: PATCHY_REQUIRE_FLATPAK_REPO=1 but PATCHY_FLATPAK_GPG_KEY is not set." >&2
  echo "Create the signing key and ~/.patchy-release-env (packaging/linux/README.md)." >&2
  exit 1
fi

VERSION=$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9.]+).*$/\1/p' "$ROOT/CMakeLists.txt" | head -1)
[ -n "$VERSION" ] || { echo "ERROR: could not read the project version from CMakeLists.txt"; exit 1; }

ARCH=$(flatpak --default-arch)
# Every arch but x86_64 names itself in its file names, so an arm bundle can never pass for
# the x86_64 release files; the x86_64 names stay what the release scripts expect.
arch_suffix() { [ "$1" = "x86_64" ] || printf -- '-%s' "$1"; }
bundle_path() { printf '%s/Patchy-%s%s.flatpak' "$PACKAGE_DIR" "$VERSION" "$(arch_suffix "$1")"; }
BUNDLE=$(bundle_path "$ARCH")
REPO_TAR="$PACKAGE_DIR/Patchy-$VERSION$(arch_suffix "$ARCH")-flatpak-repo.tar"

# Other arches to sign into the repository: checked before the long build.
IMPORT_ARCHES=()
IMPORT_FILES=()
for entry in ${PATCHY_FLATPAK_IMPORT_BUNDLES:-}; do
  import_arch=${entry%%=*}
  import_file=${entry#*=}
  if [ "$import_arch" = "$entry" ] || [ -z "$import_arch" ] || [ "$import_arch" = "$ARCH" ]; then
    echo "ERROR: PATCHY_FLATPAK_IMPORT_BUNDLES entry '$entry' must be <other arch>=<bundle path>" >&2
    exit 1
  fi
  [ -s "$import_file" ] || { echo "ERROR: the $import_arch bundle to import is missing: $import_file" >&2; exit 1; }
  IMPORT_ARCHES+=("$import_arch")
  IMPORT_FILES+=("$import_file")
done
if [ "${#IMPORT_ARCHES[@]}" -gt 0 ] && [ -z "$GPG_KEY" ]; then
  echo "ERROR: PATCHY_FLATPAK_IMPORT_BUNDLES needs PATCHY_FLATPAK_GPG_KEY (imports only go into the signed repository)" >&2
  exit 1
fi

# Qt PDF comes from the manifest's base app (README.md here, "Qt PDF"), which flatpak-builder
# takes from this user's installation like the SDK: checked before the long build. Its files
# are also the list the package is checked against below.
MANIFEST="$ROOT/packaging/linux/flatpak/$APP_ID.yml"
BASE_APP=$(sed -nE 's/^base:[[:space:]]*([A-Za-z0-9._-]+).*$/\1/p' "$MANIFEST" | head -1)
BASE_VERSION=$(sed -nE "s/^base-version:[[:space:]]*'?([0-9.]+)'?.*$/\1/p" "$MANIFEST" | head -1)
[ -n "$BASE_APP" ] && [ -n "$BASE_VERSION" ] || { echo "ERROR: could not read base and base-version from $MANIFEST" >&2; exit 1; }
BASE_REF="$BASE_APP//$BASE_VERSION"
if ! flatpak info --user "$BASE_REF" >/dev/null 2>&1; then
  echo "ERROR: the base app $BASE_REF (Qt PDF) is not installed. Install it with:" >&2
  echo "  flatpak install --user -y flathub $BASE_REF" >&2
  exit 1
fi
BASE_FILES="$(flatpak info --user --show-location "$BASE_REF")/files"
[ -d "$BASE_FILES/lib" ] || { echo "ERROR: no files at $BASE_FILES" >&2; exit 1; }
# libQt6Pdf links Qt's private API, which has no compatibility promise across Qt releases:
# the base app's Qt PDF must come from the very Qt release the SDK (and so the runtime) has.
SDK_REF="$(sed -nE 's/^sdk:[[:space:]]*([A-Za-z0-9._-]+).*$/\1/p' "$MANIFEST" | head -1)//$(sed -nE "s/^runtime-version:[[:space:]]*'?([0-9.]+)'?.*$/\1/p" "$MANIFEST" | head -1)"
qt_release() { local found=("$@"); [ -e "${found[0]}" ] && basename "${found[0]}" | sed -E 's/^.*\.so\.//'; }
SDK_QT=$(qt_release "$(flatpak info --user --show-location "$SDK_REF")"/files/lib/*-linux-gnu/libQt6Core.so.6.*.*) || true
BASE_QT=$(qt_release "$BASE_FILES"/lib/*-linux-gnu/libQt6Pdf.so.6.*.*) || true
if [ -z "$SDK_QT" ] || [ "$SDK_QT" != "$BASE_QT" ]; then
  echo "ERROR: $BASE_REF has Qt PDF ${BASE_QT:-(none)} but $SDK_REF has Qt ${SDK_QT:-(not found)}." >&2
  echo "Update both (flatpak update --user $SDK_REF $BASE_REF) and wait for Flathub's base app to catch up with the runtime." >&2
  exit 1
fi
echo "== Qt PDF $BASE_QT from $BASE_REF, commit $(flatpak info --user --show-commit "$BASE_REF") =="

mkdir -p "$PACKAGE_DIR"
# Every core but four (at least one), so the remote machine stays usable. A dedicated
# build VM passes PATCHY_FLATPAK_JOBS to use all of its cores; a machine that only builds
# sets PATCHY_BUILD_JOBS in ~/.patchy-build-env (docs/building.md).
if [ -f "$HOME/.patchy-build-env" ]; then . "$HOME/.patchy-build-env"; fi
JOBS=${PATCHY_FLATPAK_JOBS:-${PATCHY_BUILD_JOBS:-$(( $(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 5) - 4 ))}}
[ "$JOBS" -ge 1 ] || JOBS=1
# Delete ALL previous bundles up front (not just this version's): if the build fails,
# nothing stale remains for the newest-file upload script to pick up by accident.
rm -f "${ROOT:?}/build/package"/Patchy-*.flatpak "${ROOT:?}/build/package"/Patchy-*-flatpak-repo.tar
# A new token invalidates only the app module's cached build and refreshes the
# timestamp. The generated manifest resolves its source path from its new folder.
RELEASE_MANIFEST="$ROOT/build/flatpak-release-manifest.yml"
python3 "$ROOT/scripts/release/prepare-flatpak-manifest.py" --root "$ROOT" --output "$RELEASE_MANIFEST"
nice -n 10 flatpak-builder --jobs="$JOBS" --force-clean --repo="$REPO_DIR" "$BUILD_DIR" "$RELEASE_MANIFEST"

# The exported desktop entry and the AppStream metainfo must validate with this host's
# tools when they are installed (GitHub issue 208). The AppImage build checks its own copy
# of the desktop file with Ubuntu 22.04's older validator (docs/appimage.md).
if command -v desktop-file-validate >/dev/null; then
  desktop-file-validate "$BUILD_DIR/export/share/applications/$APP_ID.desktop" \
    || { echo "ERROR: the Flatpak's desktop file fails desktop-file-validate" >&2; exit 1; }
else
  echo "NOTE: desktop-file-validate is not installed; the desktop file was not validated" >&2
fi
if command -v appstreamcli >/dev/null; then
  appstreamcli validate --no-net "$BUILD_DIR/files/share/metainfo/$APP_ID.metainfo.xml" \
    || { echo "ERROR: the Flatpak's metainfo fails appstreamcli validate" >&2; exit 1; }
else
  echo "NOTE: appstreamcli is not installed; the metainfo was not validated" >&2
fi
# The .patchyscript type (docs/scripting-packages.md): Flatpak exports a mime package only
# under the app id, so a misnamed one would silently leave double-clicks unregistered.
MIME_PACKAGE="$BUILD_DIR/export/share/mime/packages/$APP_ID.xml"
[ -f "$MIME_PACKAGE" ] || { echo "ERROR: the Flatpak exports no mime package ($MIME_PACKAGE)" >&2; exit 1; }
if command -v xmllint >/dev/null; then
  xmllint --noout "$MIME_PACKAGE" || { echo "ERROR: the Flatpak's mime package is not well-formed XML" >&2; exit 1; }
fi
for notice in LICENSE NOTICE-THIRD-PARTY.md; do
  cmp "$ROOT/$notice" "$BUILD_DIR/files/share/licenses/$APP_ID/$notice"
done
# GEGL's labels follow Patchy's language from GEGL's own catalogs, inside the app (the
# manifest's separate-locales: false; a .Locale extension is not in the bundle).
[ -f "$BUILD_DIR/files/share/locale/de/LC_MESSAGES/gegl-0.4.mo" ] && [ ! -L "$BUILD_DIR/files/share/locale/de" ] \
  || { echo "ERROR: GEGL's German catalog is not inside the Flatpak's files" >&2; exit 1; }
# Qt PDF (README.md here, "Qt PDF"): the library and its notices ship, and nothing else of the
# base app does (a base file still in the package, unchanged, means the manifest's cleanup
# step missed it: QtWebEngine must never ship).
LICENSE_DIR="$BUILD_DIR/files/share/licenses/$APP_ID"
for required in "$BUILD_DIR/files/lib/libQt6Pdf.so.6" "$LICENSE_DIR/qtpdf-SOURCES.txt" "$LICENSE_DIR/qtpdf-baseapp-manifest.json" \
    "$LICENSE_DIR/qtpdf-LICENSE.Chromium.txt"; do
  [ -e "$required" ] || { echo "ERROR: the Flatpak has no $required (Qt PDF)" >&2; exit 1; }
done
for spdx in "$BASE_FILES"/lib/sbom/qtpdf-*.spdx; do
  cmp "$spdx" "$LICENSE_DIR/qt/$(basename "$spdx")" || { echo "ERROR: the Flatpak's Qt PDF SPDX notice differs from the base app's" >&2; exit 1; }
done
LEFTOVER=$(cd "$BASE_FILES" && find . -mindepth 1 ! -type d | LC_ALL=C sort | while IFS= read -r rel; do
  case "$rel" in ./lib/libQt6Pdf.so.*|./lib/*-linux-gnu/libQt6Pdf.so.*) continue ;; esac
  shipped="$BUILD_DIR/files/${rel#./}"
  if [ -L "$rel" ]; then
    if [ -L "$shipped" ] && [ "$(readlink "$shipped")" = "$(readlink "$rel")" ]; then echo "$rel"; fi
  elif [ -f "$shipped" ] && [ ! -L "$shipped" ] && cmp -s "$rel" "$shipped"; then
    echo "$rel"
  fi
done)
if [ -n "$LEFTOVER" ]; then
  echo "ERROR: base app files are still in the Flatpak (baseapp-qtpdf.sh drop missed them):" >&2
  echo "$LEFTOVER" | head -20 >&2
  exit 1
fi

# Proves the sandboxed app runs with no display before any bundle exists. The Qt
# offscreen platform comes from the org.kde.Platform runtime, not from this repo, so
# this is the one check that the runtime still ships it and that --headless works
# inside the sandbox. flatpak-builder --run uses the build directory the bundle is
# exported from, so nothing is installed on the build machine. --headless never
# forwards to a running Patchy; PATCHY_SETTINGS_DIR keeps the run out of the real
# settings; the temp directory lives under $HOME because that is what the sandbox
# can see. The same check runs in the Windows and macOS packagers.
echo "== headless smoke check (the sandboxed app must run with no display) =="
SMOKE=$(mktemp -d "$HOME/.patchy-flatpak-smoke.XXXXXX")
trap 'case "$SMOKE" in */.patchy-flatpak-smoke.?*) rm -rf "$SMOKE" ;; esac' EXIT
mkdir -p "$SMOKE/settings"
# Also runs a GEGL filter through the babl/GEGL modules the manifest builds.
cp "$ROOT/packaging/gegl-smoke.js" "$SMOKE/smoke.js"
smoke_status=0
timeout 180 flatpak-builder --run "$BUILD_DIR" "$RELEASE_MANIFEST" \
  env PATCHY_SETTINGS_DIR="$SMOKE/settings" PATCHY_NO_SOUND=1 \
  patchy --headless --run-script "$SMOKE/smoke.js" --script-output "$SMOKE/smoke-output.txt" \
  > "$SMOKE/smoke-console.txt" 2>&1 || smoke_status=$?
if [ "$smoke_status" != "0" ]; then
  echo "ERROR: headless smoke check failed (exit $smoke_status). Console output:" >&2
  cat "$SMOKE/smoke-console.txt" >&2
  exit 1
fi
if [ "$(tail -n 1 "$SMOKE/smoke-output.txt" 2>/dev/null)" != "[done]" ]; then
  echo "ERROR: headless smoke check output did not end with [done]:" >&2
  cat "$SMOKE/smoke-output.txt" >&2 2>/dev/null || true
  exit 1
fi
echo "Headless smoke check passed."
timeout 180 flatpak-builder --run "$BUILD_DIR" "$RELEASE_MANIFEST" patchy-mcp --check

# Every library the package's own programs and libraries link must resolve in the sandbox:
# a module that linked a base app library the cleanup then removed fails here.
echo "== linked libraries resolve in the sandbox =="
UNRESOLVED=$(timeout 300 flatpak-builder --run "$BUILD_DIR" "$RELEASE_MANIFEST" sh -c \
  'find /app \( -name "*.so*" -o -path "/app/bin/*" \) -type f | while IFS= read -r f; do ldd "$f" 2>/dev/null | sed -n "s|^[[:space:]]*\([^[:space:]]*\) => not found.*|$f: \1|p"; done')
if [ -n "$UNRESOLVED" ]; then
  echo "ERROR: libraries the Flatpak links are missing in its sandbox:" >&2
  echo "$UNRESOLVED" >&2
  exit 1
fi

# packaging/package-selftest.js, as the Windows and macOS packages run it: every codec writes
# and reads back, PDF included, so a Flatpak without PDF import is refused here (as
# make-dmg.sh refuses a tree built without Qt PDF), plus fonts, automatic selection and G'MIC.
echo "== package self-test (PDF opening included) =="
cp "$ROOT/packaging/package-selftest.js" "$SMOKE/selftest.js"
mkdir -p "$SMOKE/selftest-settings" "$SMOKE/selftest"
selftest_status=0
timeout 300 flatpak-builder --run "$BUILD_DIR" "$RELEASE_MANIFEST" \
  env PATCHY_SETTINGS_DIR="$SMOKE/selftest-settings" PATCHY_NO_SOUND=1 \
  patchy --headless --run-script "$SMOKE/selftest.js" --script-output "$SMOKE/selftest-output.txt" \
  --script-arg "work=$SMOKE/selftest" --script-arg "version=$VERSION" \
  > "$SMOKE/selftest-console.txt" 2>&1 || selftest_status=$?
if [ "$selftest_status" != "0" ] || [ "$(tail -n 1 "$SMOKE/selftest-output.txt" 2>/dev/null)" != "[done]" ]; then
  echo "ERROR: the package self-test failed in the Flatpak (exit $selftest_status):" >&2
  tail -n 20 "$SMOKE/selftest-output.txt" >&2 2>/dev/null || true
  tail -n 20 "$SMOKE/selftest-console.txt" >&2
  exit 1
fi
grep -qx "codec ok: pdf" "$SMOKE/selftest-output.txt" \
  || { echo "ERROR: the package self-test did not open a PDF in the Flatpak" >&2; exit 1; }
echo "Package self-test passed (PDF import works)."

# --runtime-repo records where org.kde.Platform lives in the bundle metadata. A
# single-file bundle has no origin remote, so without it `flatpak install` on a machine
# with no Flathub remote fails with "requires the runtime ... which was not found"
# (GitHub issue 14, CachyOS with no preconfigured remotes).
if [ -z "$GPG_KEY" ]; then
  echo "NOTE: PATCHY_FLATPAK_GPG_KEY is not set: no repository is built, and installs of" >&2
  echo "this bundle will not update through flatpak. Not a release artifact." >&2
  flatpak build-bundle --runtime-repo="$FLATHUB_REPO" \
    "$REPO_DIR" "$BUNDLE" "$APP_ID"
  echo "Bundle written: $BUNDLE"
  exit 0
fi

# The repository users update from (GitHub issue 28). $REPO_DIR collects every local
# build, so the published repository is made fresh from the one commit just built: a
# signed copy of the app ref only (no Debug ref), a from-scratch static delta so a first
# install is a few large downloads instead of thousands of small ones, and the two
# files users point flatpak at. The bundle is exported from this same signed commit
# with --repo-url, so a bundle install gets the repository as its origin and updates
# from it like a repository install does.
# Imported arches join $REPO_DIR first, replacing any earlier import of the same arch. Only
# this build's arch and this run's imports are published, never a stale ref of another arch
# that an earlier run left in $REPO_DIR.
ARCHES=("$ARCH")
APP_REFS=("app/$APP_ID/$ARCH/master")
for i in "${!IMPORT_ARCHES[@]}"; do
  import_ref="app/$APP_ID/${IMPORT_ARCHES[$i]}/master"
  flatpak build-import-bundle --no-update-summary --ref="$import_ref" "$REPO_DIR" "${IMPORT_FILES[$i]}"
  ostree --repo="$REPO_DIR" rev-parse "$import_ref" >/dev/null \
    || { echo "ERROR: importing ${IMPORT_FILES[$i]} did not create $import_ref" >&2; exit 1; }
  echo "Imported $import_ref from ${IMPORT_FILES[$i]}"
  ARCHES+=("${IMPORT_ARCHES[$i]}")
  APP_REFS+=("$import_ref")
done
rm -rf "${ROOT:?}/build/flatpak-publish"
mkdir -p "$PUBLISH_DIR"
ostree init --repo="$PUBLISH_DIR/repo" --mode=archive-z2
flatpak build-commit-from --src-repo="$REPO_DIR" --gpg-sign="$GPG_KEY" "${GPG_HOMEDIR_ARGS[@]}" \
  --no-update-summary "$PUBLISH_DIR/repo" "${APP_REFS[@]}"
flatpak build-update-repo --title="Patchy" --homepage=https://github.com/SethRobinson/Patchy \
  --default-branch=master --gpg-sign="$GPG_KEY" "${GPG_HOMEDIR_ARGS[@]}" \
  --generate-static-deltas "$PUBLISH_DIR/repo"

gpg "${GPG_CLI_ARGS[@]}" --export "$GPG_KEY" > "$PUBLISH_DIR/patchy.gpg"
[ -s "$PUBLISH_DIR/patchy.gpg" ] || { echo "ERROR: could not export the public key $GPG_KEY" >&2; exit 1; }
GPG_KEY_BASE64=$(base64 -w0 "$PUBLISH_DIR/patchy.gpg")
cat > "$PUBLISH_DIR/patchy.flatpakrepo" <<EOF
[Flatpak Repo]
Title=Patchy
Comment=Patchy image editor releases
Homepage=https://github.com/SethRobinson/Patchy
Url=$REPO_URL
DefaultBranch=master
GPGKey=$GPG_KEY_BASE64
EOF
cat > "$PUBLISH_DIR/$APP_ID.flatpakref" <<EOF
[Flatpak Ref]
Name=$APP_ID
Title=Patchy
Branch=master
IsRuntime=false
Url=$REPO_URL
SuggestRemoteName=patchy
Homepage=https://github.com/SethRobinson/Patchy
RuntimeRepo=$FLATHUB_REPO
GPGKey=$GPG_KEY_BASE64
EOF

for bundle_arch in "${ARCHES[@]}"; do
  arch_bundle=$(bundle_path "$bundle_arch")
  flatpak build-bundle --arch="$bundle_arch" --runtime-repo="$FLATHUB_REPO" --repo-url="$REPO_URL" \
    --gpg-keys="$PUBLISH_DIR/patchy.gpg" \
    "$PUBLISH_DIR/repo" "$arch_bundle" "$APP_ID"
  echo "Bundle written: $arch_bundle"
done

# One tar for the upload script: the repo directory plus the two descriptor files.
tar -C "$PUBLISH_DIR" -cf "$REPO_TAR" \
  repo patchy.flatpakrepo "$APP_ID.flatpakref"
echo "Repository written: $REPO_TAR"
