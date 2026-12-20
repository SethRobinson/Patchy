#!/usr/bin/env bash
# Release verification on the mac build host (docs/release-process.md): the MCP client
# suite against the built connector and against the connector inside the release dmg, the
# package self-test (codecs with PDF import, fonts, automatic selection) and the
# downloadable text recognition engine inside the dmg, and the values Homebrew's cask
# relies on.
# scripts/release/verify-remote.ps1 -Target mac pipes this script over ssh after the full
# native suites; it can also run on the host by hand:
#   bash scripts/release/verify-mac.sh <version>
set -euo pipefail
VERSION="${1:?usage: verify-mac.sh <version>}"
cd "$HOME/patchy/src"
export QT_QPA_PLATFORM=offscreen
unset PATCHY_UI_TEST_FILTER
PYTHON=.deps/mcp-client-py312/bin/python
DMG="build/package/Patchy-$VERSION.dmg"
[ -f "$DMG" ] || { echo "missing $DMG (run the mac builder first)" >&2; exit 1; }

echo '== NATIVE MCP SUITE =='
nice -n 10 "$PYTHON" tests/mcp_client_tests.py build/mac-release/Patchy.app/Contents/MacOS/patchy-mcp

mount_dir="$PWD/build/verify-dmg-check"
mkdir -p "$mount_dir"
hdiutil attach -readonly -nobrowse -mountpoint "$mount_dir" "$DMG"
trap 'diskutil eject "$mount_dir"' EXIT
licenses="$mount_dir/Patchy.app/Contents/Resources/licenses"
for notice in LICENSE NOTICE-THIRD-PARTY.md; do
  cmp "$notice" "$licenses/$notice"
done
cmp build/mac-release/Patchy.app/Contents/Resources/licenses/libomp-LICENSE.txt "$licenses/libomp-LICENSE.txt"
for qt_module in qtbase qtdeclarative qtimageformats qtsvg qtpdf; do
  cmp ".deps/Qt/6.8.3/macos/sbom/$qt_module-6.8.3.spdx" "$licenses/qt/$qt_module-6.8.3.spdx"
done
echo '== HOMEBREW CASK CONTRACT =='
# Homebrew's patchy cask installs this dmg as it is (docs/auto-update-homebrew.md, "The
# cask"): its app, depends_on, zap and livecheck stanzas name these values. A dmg that
# changes one needs the cask changed first, or brew installs break or leave files behind.
cask_info="$mount_dir/Patchy.app/Contents/Info.plist"
[ -f "$cask_info" ] || { echo '[FAIL] Homebrew cask: no Patchy.app at the top of the dmg'; exit 1; }
cask_failed=0
cask_expect() {
  local actual
  actual=$(/usr/libexec/PlistBuddy -c "Print $1" "$cask_info" 2>/dev/null || echo '(missing)')
  if [ "$actual" != "$2" ]; then
    echo "[FAIL] Homebrew cask: $1 is '$actual', the cask needs '$2'"
    cask_failed=1
  fi
}
cask_expect CFBundleIdentifier com.rtsoft.patchy
cask_expect CFBundleShortVersionString "$VERSION"
cask_expect LSMinimumSystemVersion 12.0
cask_archs=$(lipo -archs "$mount_dir/Patchy.app/Contents/MacOS/Patchy")
case " $cask_archs " in
  *" arm64 "*) ;;
  *) echo "[FAIL] Homebrew cask: the app is built for '$cask_archs', the cask needs arm64"; cask_failed=1 ;;
esac
if ! [[ "v$VERSION" =~ ^v[0-9]+(\.[0-9]+)+$ ]]; then
  echo "[FAIL] Homebrew cask: tag v$VERSION does not match the cask's livecheck regex"
  cask_failed=1
fi
[ "$cask_failed" = 0 ] || exit 1
echo "[PASS] dmg fits the Homebrew cask: Patchy.app, com.rtsoft.patchy $VERSION, macOS 12+, $cask_archs"
echo '== DMG PACKAGE SELF-TEST =='
# packaging/package-selftest.js, as verify-windows-package.ps1 runs it on the unpacked
# Windows package: every codec writes and reads back (PDF included, so a dmg built without
# Qt PDF fails here), the bundled font, translations and automatic selection. macOS ships
# no timeout(1), hence the watchdog; its sleep is killed first so no orphan holds the
# ssh session's stdout open.
selftest_work="$HOME/patchy/src/build/verify-selftest"
rm -rf "$HOME/patchy/src/build/verify-selftest"
mkdir -p "$selftest_work/settings"
: > "$selftest_work/output.txt"
PATCHY_SETTINGS_DIR="$selftest_work/settings" PATCHY_NO_SOUND=1 \
  nice -n 10 "$mount_dir/Patchy.app/Contents/MacOS/Patchy" --headless \
  --run-script "$PWD/packaging/package-selftest.js" --script-output "$selftest_work/output.txt" \
  --script-arg "work=$selftest_work/work" --script-arg "version=$VERSION" \
  > "$selftest_work/console.txt" 2>&1 &
selftest_pid=$!
( sleep 300 && kill -9 "$selftest_pid" 2>/dev/null ) 2>/dev/null &
selftest_watchdog=$!
selftest_status=0
wait "$selftest_pid" || selftest_status=$?
pkill -P "$selftest_watchdog" 2>/dev/null || true
kill "$selftest_watchdog" 2>/dev/null || true
wait "$selftest_watchdog" 2>/dev/null || true
if [ "$selftest_status" != "0" ] || [ "$(tail -n 1 "$selftest_work/output.txt")" != "[done]" ]; then
  echo "[FAIL] package self-test in the dmg (exit $selftest_status):"
  tail -n 20 "$selftest_work/output.txt"
  tail -n 20 "$selftest_work/console.txt"
  exit 1
fi
echo "[PASS] dmg package self-test: $(grep -c '^codec ok' "$selftest_work/output.txt") codecs, PDF import included"
echo '== DMG TEXT RECOGNITION ENGINE =='
# The downloadable PP-OCR engine inside the package (docs/ocr-engines.md, "PP-OCR"): listed
# as a download while its models folder is empty, then reading drawn text from this host's
# staged models (.deps/ai-models, scripts/setup-ai-deps.sh). PATCHY_DOWNLOADED_MODELS_DIR
# keeps the runs out of the user's own models folder; nothing is downloaded.
[ -f .deps/ai-models/ppocr_v6_small_det.onnx ] || { echo 'missing .deps/ai-models/ppocr_*: run scripts/setup-ai-deps.sh' >&2; exit 1; }
ocr_work="$PWD/build/verify-ocr/dmg"
mkdir -p "$ocr_work/settings" "$ocr_work/no-models"
for ocr_mode in absent present; do
  ocr_models="$PWD/.deps/ai-models"
  ocr_arg=""
  if [ "$ocr_mode" = absent ]; then ocr_models="$ocr_work/no-models"; ocr_arg="--script-arg models=absent"; fi
  : > "$ocr_work/$ocr_mode.txt"
  # shellcheck disable=SC2086 # $ocr_arg is two plain words, or nothing
  PATCHY_SETTINGS_DIR="$ocr_work/settings" PATCHY_NO_SOUND=1 PATCHY_DOWNLOADED_MODELS_DIR="$ocr_models" \
    nice -n 10 "$mount_dir/Patchy.app/Contents/MacOS/Patchy" --headless \
    --run-script "$PWD/packaging/ocr-models-check.js" $ocr_arg --script-output "$ocr_work/$ocr_mode.txt" || true
  if [ "$(tail -n 1 "$ocr_work/$ocr_mode.txt")" != "[done]" ]; then
    echo "[FAIL] text recognition engine in the dmg (models $ocr_mode):"
    cat "$ocr_work/$ocr_mode.txt"
    exit 1
  fi
  echo "[PASS] dmg, models $ocr_mode: $(tail -n 2 "$ocr_work/$ocr_mode.txt" | head -n 1)"
done
echo '== DMG MCP SUITE =='
nice -n 10 "$PYTHON" tests/mcp_client_tests.py "$mount_dir/Patchy.app/Contents/MacOS/patchy-mcp"
echo '== ALL MAC RELEASE CHECKS PASSED =='
# end of script (a comment absorbs a carriage return a Windows pipe may append)
