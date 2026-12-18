#!/usr/bin/env bash
# Builds the distributable macOS artifact: build/package/Patchy-<version>.dmg
# Run from a built mac-release tree (scripts/remote/remote-build.ps1 -Target mac, or
# locally: cmake --preset mac-release && cmake --build --preset mac-release):
#   bash packaging/macos/make-dmg.sh
#
# Signing/notarization run only when the environment provides both:
#   PATCHY_MAC_SIGN_IDENTITY  e.g. "Developer ID Application: Robinson Technologies Corporation (XXXXXXXXXX)"
#   PATCHY_NOTARY_PROFILE     a notarytool keychain profile (xcrun notarytool store-credentials)
# Otherwise those steps are skipped with a message and an unsigned dmg is produced
# (mirrors the RT_PROJECTS gate in scripts/release/build-release.bat). See packaging/macos/README.md.
#
# PATCHY_REQUIRE_SIGNING=1 turns those skips into hard errors and additionally proves
# the result: stapler validate and spctl must both accept the finished dmg. Release
# runs set it (scripts/remote/release-mac.ps1) because an unsigned or un-notarized dmg
# is not a shippable artifact -- Gatekeeper refuses to open it -- and the skip messages
# scroll past in a long build log. Leave it unset for a local unsigned dev build.
#
# The Intel test build (docs/platform.md, "Intel Mac test build") is packaged from its own tree:
#   PATCHY_MAC_PRESET=mac-x86_64-release bash packaging/macos/make-dmg.sh
# An x86_64 tree never writes into build/package, which holds only the release dmg the
# release scripts pick up: it writes build/package-intel/PatchyMacOSIntel.dmg. That name has
# no version because it is the permanent name of the Intel download (the Apple silicon dmg
# gets its permanent name, PatchyMacOS.dmg, from the publish script).
# PATCHY_DMG_WITHOUT_GEGL=1 (x86_64 only) packages a tree that has no GEGL bundle.
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
[ -n "$ROOT" ] && [ -f "$ROOT/CMakeLists.txt" ] || { echo "ERROR: could not find the repository root"; exit 1; }

# Scratch folders come from mktemp with a patchy-dmg prefix, and are deleted only when
# their path still carries it (AGENTS.md, destructive deletes).
SCRATCH_PARENT="${TMPDIR:-/tmp}"
SCRATCH_PARENT="${SCRATCH_PARENT%/}"
remove_scratch() {
  local dir
  for dir in "$@"; do
    case "$dir" in
      */patchy-dmg-*.?*) rm -rf "$dir" ;;
      "") ;;
      *) echo "WARNING: not deleting unexpected scratch path '$dir'" >&2 ;;
    esac
  done
}

PRESET="${PATCHY_MAC_PRESET:-mac-release}"
case "$PRESET" in
  mac-release|mac-x86_64-release) ;;
  *) echo "ERROR: PATCHY_MAC_PRESET is '$PRESET'; expected mac-release or mac-x86_64-release."; exit 1 ;;
esac
BUILD_DIR="build/$PRESET"
APP="$BUILD_DIR/Patchy.app"
QT_BIN=".deps/Qt/6.8.3/macos/bin"

[ -d "$APP" ] || { echo "ERROR: $APP not found; build the $PRESET preset first."; exit 1; }
[ -x "$QT_BIN/macdeployqt" ] || { echo "ERROR: $QT_BIN/macdeployqt not found."; exit 1; }
# The architecture the tree was configured for decides the folders and the dmg name.
. "$ROOT/scripts/mac-arch.sh"
MAC_ARCH=$(patchy_mac_arch_of_build "$BUILD_DIR")
MAC_ARCH_SUFFIX=$(patchy_mac_arch_suffix "$MAC_ARCH")
WITHOUT_GEGL=0
if [ "$MAC_ARCH" = "arm64" ]; then
  PACKAGE_DIR="$ROOT/build/package"
  VOLUME_SUFFIX=""
else
  PACKAGE_DIR="$ROOT/build/package-intel"
  VOLUME_SUFFIX=" Intel"
  [ "${PATCHY_DMG_WITHOUT_GEGL:-0}" != "1" ] || WITHOUT_GEGL=1
fi
echo "== packaging $BUILD_DIR ($MAC_ARCH) =="
# Packaging always records its own build date, even when the source is unchanged.
export PATH="$HOME/.patchy-tools/bin:$HOME/.local/bin:$PATH"
JOBS=$(( $(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 5) - 4 ))
[ "$JOBS" -ge 1 ] || JOBS=1
nice -n 10 cmake --build "$BUILD_DIR" --target patchy_refresh_build_stamp -j "$JOBS"
nice -n 10 cmake --build "$BUILD_DIR" --target patchy_bundle_resources -j "$JOBS"
# The G'MIC engine must be multithreaded in a release (docs/gmic.md, "Threads").
grep -q '^PATCHY_GMIC_OPENMP_ENABLED:INTERNAL=TRUE$' "$BUILD_DIR/CMakeCache.txt" || {
  echo "ERROR: $BUILD_DIR has a single-threaded G'MIC engine; run PATCHY_MAC_ARCH=$MAC_ARCH bash scripts/setup-openmp-mac.sh, then rebuild."
  exit 1
}
# A release opens PDFs: without the kit's Qt PDF add-on the build quietly compiles the
# stub (the dmgs through 1.56 shipped that way). docs/building.md, "macOS and Linux".
grep -q '^PATCHY_PDF_IMPORT_ENABLED:INTERNAL=TRUE$' "$BUILD_DIR/CMakeCache.txt" || {
  echo "ERROR: $BUILD_DIR was built without PDF import (no Qt PDF in .deps/Qt/6.8.3/macos); run"
  echo "  ~/.patchy-tools/bin/aqt install-qt mac desktop 6.8.3 -m qtpdf --noarchives -O \"$ROOT/.deps/Qt\""
  echo "then rebuild the $PRESET preset."
  exit 1
}
# A release carries Patchy's own GEGL, its licenses, and a SOURCES.txt whose archives are all
# in sources.lock (docs/gegl-filters.md, "Bundled GEGL" and "Sources").
if [ "$WITHOUT_GEGL" = "1" ]; then
  [ ! -e "$APP/Contents/Frameworks/gegl" ] || {
    echo "ERROR: PATCHY_DMG_WITHOUT_GEGL=1 but $APP carries a GEGL bundle; unset it to package and check that bundle."
    exit 1
  }
  echo "PATCHY_DMG_WITHOUT_GEGL=1: packaging an Intel test build with no GEGL filters."
else
  for gegl_file in Frameworks/gegl/lib/libgegl-0.4.0.dylib Resources/gegl/licenses/SOURCES.txt \
                   Resources/gegl/licenses/gegl-COPYING.txt Resources/gegl/licenses/gegl-COPYING.LESSER.txt \
                   Resources/gegl/licenses/babl-COPYING.txt Resources/gegl/licenses/libintl-COPYING.LIB.txt \
                   Resources/gegl/licenses/pcre2-LICENCE.txt MacOS/patchy-gegl-host; do
    [ -f "$APP/Contents/$gegl_file" ] || {
      echo "ERROR: $APP has no Contents/$gegl_file; build GEGL with scripts/dev/gegl/build-gegl-macos.sh, then rebuild."
      exit 1
    }
  done
  PATCHY_GEGL_SCRIPTS="$ROOT/scripts/dev/gegl"
  . "$PATCHY_GEGL_SCRIPTS/common.sh"
  patchy_gegl_check_sources "$APP/Contents/Resources/gegl/licenses/SOURCES.txt" || exit 1
fi

VERSION=$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$APP/Contents/Info.plist")
if [ "$MAC_ARCH" = "arm64" ]; then
  DMG="$PACKAGE_DIR/Patchy-$VERSION.dmg"
else
  DMG="$PACKAGE_DIR/PatchyMacOSIntel.dmg"
fi
mkdir -p "$PACKAGE_DIR"
# Delete ALL previous dmgs up front (not just this version's): if any later step fails,
# nothing stale remains for the newest-file upload script to pick up by accident. Each
# architecture clears only its own folder.
if [ "$MAC_ARCH" = "arm64" ]; then
  rm -f "${ROOT:?}/build/package"/Patchy-*.dmg
else
  rm -f "${ROOT:?}/build/package-intel/PatchyMacOSIntel.dmg"
fi

STAGE=$(mktemp -d "$SCRATCH_PARENT/patchy-dmg-stage.XXXXXX")
trap 'remove_scratch "$STAGE"' EXIT
cp -R "$APP" "$STAGE/Patchy.app"
# Dev-tree extras that are not part of the shipped app: the build no longer copies test-fixtures into
# the bundle, but long-lived build trees keep the old copy, and the UI tests stage plug-ins there.
rm -rf "${STAGE:?}/Patchy.app/Contents/MacOS/test-fixtures"
# A build tree from the GIMP plug-in branch keeps that removed helper in its bundle.
rm -f "${STAGE:?}/Patchy.app/Contents/MacOS/patchy-gimp-host"

echo "== macdeployqt (bundling Qt frameworks and plugins) =="
"$QT_BIN/macdeployqt" "$STAGE/Patchy.app" -executable="$STAGE/Patchy.app/Contents/MacOS/patchy-mcp"
[ -d "$STAGE/Patchy.app/Contents/Frameworks/QtPdf.framework" ] || {
  echo "ERROR: macdeployqt bundled no QtPdf.framework; the app cannot open PDFs." >&2
  exit 1
}

# The Qt module notices Windows ships too (scripts/release/build-release.bat): the SPDX
# documents from the kit, which name each module's third-party parts (PDFium in Qt PDF)
# and carry their license texts. Before codesign, which seals Resources.
echo "== Qt license notices =="
QT_SBOM_DIR=".deps/Qt/6.8.3/macos/sbom"
mkdir -p "$STAGE/Patchy.app/Contents/Resources/licenses/qt"
for qt_module in qtbase qtdeclarative qtimageformats qtsvg qtpdf; do
  [ -f "$QT_SBOM_DIR/$qt_module-6.8.3.spdx" ] || { echo "ERROR: $QT_SBOM_DIR/$qt_module-6.8.3.spdx not found." >&2; exit 1; }
  cp "$QT_SBOM_DIR/$qt_module-6.8.3.spdx" "$STAGE/Patchy.app/Contents/Resources/licenses/qt/"
done

# macdeployqt bundles libqcocoa only; the offscreen platform is what --headless loads,
# so it is copied by hand. It lands before codesign so the hardened-runtime signature
# covers it, and the smoke check below proves it loads from the bundle.
QT_OFFSCREEN_PLUGIN="$QT_BIN/../plugins/platforms/libqoffscreen.dylib"
if [ ! -f "$QT_OFFSCREEN_PLUGIN" ]; then
  echo "ERROR: $QT_OFFSCREEN_PLUGIN not found; install the matching Qt platform plugins." >&2
  exit 1
fi
echo "== copy Qt offscreen platform plugin =="
mkdir -p "$STAGE/Patchy.app/Contents/PlugIns/platforms"
cp "$QT_OFFSCREEN_PLUGIN" "$STAGE/Patchy.app/Contents/PlugIns/platforms/libqoffscreen.dylib"

# The kit's cocoa plugin crashes when an accessibility client has read a list that is
# then reset (GitHub issue 95); the bundle carries the patched build instead
# (docs/building-qt.md, "Patched Qt cocoa plugin"). Before codesign, like the plugin above.
PATCHED_COCOA_PLUGIN=".deps/qt-cocoa-6.8.3-patched$MAC_ARCH_SUFFIX/platforms/libqcocoa.dylib"
BUNDLED_COCOA_PLUGIN="$STAGE/Patchy.app/Contents/PlugIns/platforms/libqcocoa.dylib"
if [ ! -f "$PATCHED_COCOA_PLUGIN" ]; then
  echo "ERROR: $PATCHED_COCOA_PLUGIN not found; run PATCHY_MAC_ARCH=$MAC_ARCH bash scripts/setup-qt-cocoa-patch-mac.sh." >&2
  exit 1
fi
[ -f "$BUNDLED_COCOA_PLUGIN" ] || { echo "ERROR: macdeployqt bundled no cocoa plugin." >&2; exit 1; }
echo "== replace the Qt cocoa platform plugin with the patched build =="
cp "$PATCHED_COCOA_PLUGIN" "$BUNDLED_COCOA_PLUGIN"
cmp -s "$PATCHED_COCOA_PLUGIN" "$BUNDLED_COCOA_PLUGIN" || { echo "ERROR: the bundled cocoa plugin is not the patched build." >&2; exit 1; }
APP_ARCHS=$(lipo -archs "$STAGE/Patchy.app/Contents/MacOS/Patchy")
PLUGIN_ARCHS=$(lipo -archs "$BUNDLED_COCOA_PLUGIN")
for arch in $APP_ARCHS; do
  case " $PLUGIN_ARCHS " in
    *" $arch "*) ;;
    *) echo "ERROR: the patched cocoa plugin ($PLUGIN_ARCHS) has no $arch slice for the app." >&2; exit 1 ;;
  esac
done

if [ -n "${PATCHY_MAC_SIGN_IDENTITY:-}" ]; then
  if [ -n "${PATCHY_KEYCHAIN_PASSWORD:-}" ]; then
    # Disable Security.framework interaction before touching the keychain. A
    # password passed to `security unlock-keychain` alone does not forbid UI.
    # The helper has one bounded attempt and never puts the password in argv.
    echo "== unlock signing keychain (noninteractive) =="
    /usr/bin/python3 packaging/macos/unlock-keychain.py
  fi
  unset PATCHY_KEYCHAIN_PASSWORD
  echo "== codesign (hardened runtime) =="
  # Patchy's own GEGL sits in Frameworks/gegl/lib and its module folders, which --deep does
  # not reliably reach: each library is signed first (docs/gegl-filters.md).
  if [ "$WITHOUT_GEGL" != "1" ]; then
    find "$STAGE/Patchy.app/Contents/Frameworks/gegl" -type f \( -name '*.dylib' -o -name '*.so' \) -print0 |
      xargs -0 codesign --force --options runtime --timestamp -s "$PATCHY_MAC_SIGN_IDENTITY"
  fi
  # The GEGL helper needs no entitlements: it loads only these libraries, signed by the same
  # team, through their @rpath names (checked November 2, 2026 with a hardened helper).
  codesign --force --deep --options runtime --timestamp -s "$PATCHY_MAC_SIGN_IDENTITY" "$STAGE/Patchy.app"
  codesign --verify --deep --strict "$STAGE/Patchy.app"
elif [ "${PATCHY_REQUIRE_SIGNING:-0}" = "1" ]; then
  echo "ERROR: PATCHY_REQUIRE_SIGNING=1 but PATCHY_MAC_SIGN_IDENTITY is not set." >&2
  echo "A release dmg must be signed; Gatekeeper blocks an unsigned one. Check that" >&2
  echo "~/.patchy-release-env exists on this mac and exports the signing identity" >&2
  echo "(see packaging/macos/README.md)." >&2
  exit 1
else
  echo "PATCHY_MAC_SIGN_IDENTITY is not set; skipping code signing (unsigned dmg)."
fi

# Proves the staged bundle runs with no display before any artifact exists: the
# frameworks, the hand-copied offscreen plugin, fonts, and translations all come from
# $STAGE. On a release run this is the signed hardened-runtime bundle loading the
# freshly signed plugin. --headless never forwards to a running Patchy, and
# PATCHY_SETTINGS_DIR keeps the run out of the real settings. macOS ships no
# timeout(1), hence the watchdog.
echo "== headless smoke check (the staged app must run with no display) =="
SMOKE=$(mktemp -d "$SCRATCH_PARENT/patchy-dmg-smoke.XXXXXX")
trap 'remove_scratch "$STAGE" "$SMOKE"' EXIT
mkdir -p "$SMOKE/settings"
# Also runs a GEGL filter through the signed patchy-gegl-host and the bundle in Frameworks/gegl.
if [ "$WITHOUT_GEGL" = "1" ]; then
  cp packaging/macos/no-gegl-smoke.js "$SMOKE/smoke.js"
else
  cp packaging/gegl-smoke.js "$SMOKE/smoke.js"
fi
PATCHY_SETTINGS_DIR="$SMOKE/settings" PATCHY_NO_SOUND=1 \
  "$STAGE/Patchy.app/Contents/MacOS/Patchy" --headless \
  --run-script "$SMOKE/smoke.js" --script-output "$SMOKE/smoke-output.txt" \
  > "$SMOKE/smoke-console.txt" 2>&1 &
smoke_pid=$!
# The watchdog's own stderr goes to /dev/null so the job notice for its killed sleep
# never reaches the release log; && keeps it from firing after the sleep is killed.
( sleep 180 && kill -9 "$smoke_pid" 2>/dev/null ) 2>/dev/null &
smoke_watchdog=$!
smoke_status=0
wait "$smoke_pid" || smoke_status=$?
# Kill the watchdog's sleep before the watchdog itself: an orphaned sleep keeps the
# inherited stdout open, which holds an ssh-driven release session for the full 180 s
# after the script has finished. Then reap the watchdog so bash prints no "Terminated"
# job notice into the release log.
pkill -P "$smoke_watchdog" 2>/dev/null || true
kill "$smoke_watchdog" 2>/dev/null || true
wait "$smoke_watchdog" 2>/dev/null || true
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

# macdeployqt rewrites Mach-O load commands, invalidating existing signatures.
# Exercise the connector only after signing the final deployed bundle.
echo "== MCP smoke check (the staged connector must run) =="
"$STAGE/Patchy.app/Contents/MacOS/patchy-mcp" --check

echo "== dmg =="
DMG_STAGE=$(mktemp -d "$SCRATCH_PARENT/patchy-dmg-image.XXXXXX")
cp -R "$STAGE/Patchy.app" "$DMG_STAGE/"
ln -s /Applications "$DMG_STAGE/Applications"
rm -f "$DMG"
hdiutil create -volname "Patchy $VERSION$VOLUME_SUFFIX" -srcfolder "$DMG_STAGE" -ov -format UDZO "$DMG"
remove_scratch "$DMG_STAGE"

if [ -n "${PATCHY_MAC_SIGN_IDENTITY:-}" ]; then
  # Sign the DMG container itself too (spctl assesses the dmg's own signature); must
  # happen BEFORE notarization -- signing after stapling would invalidate the ticket.
  codesign --force --timestamp -s "$PATCHY_MAC_SIGN_IDENTITY" "$DMG"
fi

if [ -n "${PATCHY_MAC_SIGN_IDENTITY:-}" ] && [ -n "${PATCHY_NOTARY_PROFILE:-}" ]; then
  echo "== notarize + staple =="
  xcrun notarytool submit "$DMG" --keychain-profile "$PATCHY_NOTARY_PROFILE" --wait
  xcrun stapler staple "$DMG"

  # Positive proof, not just "the commands above ran". spctl makes the same assessment
  # Gatekeeper will make on a user's machine, and it used to end in "|| true", which
  # swallowed a rejection and let a dmg that macOS would refuse leave the build looking
  # healthy. Its "source=Notarized Developer ID" line is what distinguishes a notarized
  # dmg from one that is merely signed, so the build asserts on it rather than trusting
  # that notarytool and stapler did their jobs.
  #
  # Deliberately NOT "xcrun stapler validate": on this build mac it blocks forever
  # (measured September 2026, still spinning after 10 minutes, killed at 60s in a
  # bounded retest) and would hang every release. spctl covers the same ground in
  # about a third of a second.
  echo "== verify signature and Gatekeeper assessment =="
  if ! SPCTL_OUT=$(spctl -a -t open --context context:primary-signature -v "$DMG" 2>&1); then
    echo "ERROR: Gatekeeper rejected the finished dmg:" >&2
    echo "$SPCTL_OUT" >&2
    exit 1
  fi
  echo "$SPCTL_OUT"
  case "$SPCTL_OUT" in
    *"Notarized Developer ID"*) ;;
    *)
      echo "ERROR: the dmg was accepted, but not as a notarized artifact." >&2
      echo "Users would be warned on first open. spctl said:" >&2
      echo "$SPCTL_OUT" >&2
      exit 1
      ;;
  esac
elif [ "${PATCHY_REQUIRE_SIGNING:-0}" = "1" ]; then
  echo "ERROR: PATCHY_REQUIRE_SIGNING=1 but PATCHY_NOTARY_PROFILE is not set." >&2
  echo "A release dmg must be notarized and stapled or macOS will refuse to open it" >&2
  echo "on any machine that has not seen it before (see packaging/macos/README.md)." >&2
  exit 1
else
  echo "PATCHY_NOTARY_PROFILE and/or the sign identity are not set; skipping notarization."
fi

echo "DMG written: $DMG"
