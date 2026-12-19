#!/usr/bin/env bash
# Release verification on the linux build host (docs/release-process.md, docs/appimage.md
# "Testing"), after the full native suites:
#   - the MCP client suite on the suites' linux-flatpak-qt build (in its SDK), then inside
#     the installed Flatpak, and
#     tests/flatpak_mcp_tests.py (attachment between separate app and connector sandboxes);
#   - the downloadable text recognition engine inside the installed Flatpak and the AppImage
#     (packaging/ocr-models-check.js with this host's staged models);
#   - the AppImage: clean-distro containers (test-appimage.sh), the MCP suite through a
#     patchy-mcp symlink (AppRun's symlink dispatch), attachment across two FUSE launches,
#     and both full suites on the AppImage toolchain (make-appimage.sh --tests, which writes
#     no AppImage). --appimage-suites-elsewhere leaves that last step out: verify-remote.ps1
#     passes it when a second Linux host runs those suites beside this script
#     (scripts/release/appimage-suites.ps1).
# The Flatpak bundle is installed for this user (`flatpak install --user`), replacing the
# Patchy Flatpak installed there. scripts/release/verify-remote.ps1 -Target linux pipes this
# script over ssh; by hand on the host:
#   bash scripts/release/verify-linux.sh <version> [--appimage-suites-elsewhere]
set -euo pipefail
VERSION="${1:?usage: verify-linux.sh <version> [--appimage-suites-elsewhere]}"
APPIMAGE_SUITES_HERE=1
case "${2:-}" in
  "") ;;
  --appimage-suites-elsewhere) APPIMAGE_SUITES_HERE=0 ;;
  *) echo "unknown argument: $2" >&2; exit 2 ;;
esac
cd "$HOME/patchy/src"
export QT_QPA_PLATFORM=offscreen
export XDG_RUNTIME_DIR="/run/user/$(id -u)"
unset PATCHY_UI_TEST_FILTER
unset PATCHY_HEADLESS
if [ -d "$HOME/.patchy-tools/sysroot/usr" ]; then
  export LD_LIBRARY_PATH="$HOME/.patchy-tools/sysroot/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
PYTHON=.deps/mcp-client/bin/python
FLATPAK_BUNDLE="build/package/Patchy-$VERSION.flatpak"
APPIMAGE_FILE="$PWD/build/package/Patchy-$VERSION-x86_64.AppImage"
[ -f "$FLATPAK_BUNDLE" ] || { echo "missing $FLATPAK_BUNDLE (run the linux builder first)" >&2; exit 1; }
[ -x "$APPIMAGE_FILE" ] || { echo "missing $APPIMAGE_FILE (run the linux builder first)" >&2; exit 1; }

echo '== NATIVE MCP SUITE (linux-flatpak-qt, inside its SDK) =='
# The build the full suites just made, run in the SDK it was built in. Not linux-release:
# nothing rebuilds that preset any more, so this suite checked a weeks-old binary until the
# 1.20 settings folder change broke its recent-history test.
# Its Qt PDF is the base app's, as /app (scripts/remote/flatpak-sdk.sh).
. scripts/remote/flatpak-sdk.sh
patchy_flatpak_sdk "$PWD"
[ -x build/linux-flatpak-qt/patchy ] || { echo 'missing build/linux-flatpak-qt/patchy (run the full suites first)' >&2; exit 1; }
nice -n 10 flatpak run --user --filesystem=home --app-path="$PATCHY_SDK_APP_PATH" --command=bash "$PATCHY_SDK_REF" -c \
  'cd "$HOME/patchy/src" && .deps/mcp-client-flatpak/bin/python tests/mcp_client_tests.py build/linux-flatpak-qt/patchy-mcp'

if flatpak ps --columns=application | grep -qx com.rtsoft.patchy; then
  echo 'A Patchy Flatpak is running: close it before the installation and attachment tests.' >&2
  exit 1
fi
# flatpak_mcp_tests.py refuses an attachment endpoint it did not create. A leftover from an
# earlier run is reported, never deleted here: it may belong to a Patchy someone is using.
endpoint_dir="$XDG_RUNTIME_DIR/app/com.rtsoft.patchy"
if compgen -G "$endpoint_dir/PatchyMcp-*" >/dev/null; then
  echo "Existing attachment endpoint(s) in $endpoint_dir:" >&2
  ls -la "$endpoint_dir" >&2
  echo 'Check that nothing listens on them (ss -xlp | grep PatchyMcp) and remove them by hand.' >&2
  exit 1
fi
# A rerun finds this same version already installed by the first run, and Flatpak 1.14
# refuses a bundle at the installed version even with --reinstall, so uninstall first
# (the app's data stays; only the installation is replaced).
if flatpak info --user com.rtsoft.patchy >/dev/null 2>&1; then
  flatpak uninstall --user -y --noninteractive com.rtsoft.patchy
fi
flatpak install --user -y "$FLATPAK_BUNDLE"

echo '== FLATPAK PACKAGE SELF-TEST =='
# packaging/package-selftest.js in the installed Flatpak, as verify-mac.sh runs it in the
# dmg: every codec writes and reads back, so a Flatpak whose Qt PDF (from the base app,
# packaging/linux/README.md) is missing fails on the PDF, plus the font, automatic
# selection, GEGL and G'MIC.
selftest_work="$PWD/build/verify-selftest/flatpak"
mkdir -p "$selftest_work/settings" "$selftest_work/work"
: > "$selftest_work/output.txt"
nice -n 10 timeout 300 flatpak run --user --env=PATCHY_SETTINGS_DIR="$selftest_work/settings" --env=PATCHY_NO_SOUND=1 \
  com.rtsoft.patchy --headless --run-script "$PWD/packaging/package-selftest.js" \
  --script-output "$selftest_work/output.txt" --script-arg "work=$selftest_work/work" \
  --script-arg "version=$VERSION" > "$selftest_work/console.txt" 2>&1 || true
if [ "$(tail -n 1 "$selftest_work/output.txt")" != "[done]" ] || ! grep -qx 'codec ok: pdf' "$selftest_work/output.txt"; then
  echo '[FAIL] package self-test in the installed Flatpak:'
  tail -n 20 "$selftest_work/output.txt"
  tail -n 20 "$selftest_work/console.txt"
  exit 1
fi
echo '[PASS] package self-test in the installed Flatpak (PDF opening included)'

# The downloadable PP-OCR engine inside a package (docs/ocr-engines.md, "PP-OCR"): listed as
# a download while its models folder is empty, then reading drawn text from this host's
# staged models (.deps/ai-models, scripts/setup-ai-deps.sh). PATCHY_DOWNLOADED_MODELS_DIR
# keeps the runs out of the user's own models folder; nothing is downloaded. The Flatpak
# sees these paths through its home permission.
[ -f .deps/ai-models/ppocr_v6_small_det.onnx ] || { echo 'missing .deps/ai-models/ppocr_*: run scripts/setup-ai-deps.sh' >&2; exit 1; }
ocr_package_check() {  # flatpak | appimage
  local kind="$1" work="$PWD/build/verify-ocr/$1" mode models arg
  mkdir -p "$work/settings" "$work/no-models"
  for mode in absent present; do
    models="$PWD/.deps/ai-models"
    arg=""
    if [ "$mode" = absent ]; then models="$work/no-models"; arg="--script-arg models=absent"; fi
    : > "$work/$mode.txt"
    # shellcheck disable=SC2086 # $arg is two plain words, or nothing
    if [ "$kind" = flatpak ]; then
      nice -n 10 timeout 300 flatpak run --user --env=PATCHY_SETTINGS_DIR="$work/settings" --env=PATCHY_NO_SOUND=1 \
        --env=PATCHY_DOWNLOADED_MODELS_DIR="$models" com.rtsoft.patchy --headless \
        --run-script "$PWD/packaging/ocr-models-check.js" $arg --script-output "$work/$mode.txt" || true
    else
      PATCHY_SETTINGS_DIR="$work/settings" PATCHY_NO_SOUND=1 PATCHY_DOWNLOADED_MODELS_DIR="$models" \
        nice -n 10 timeout 300 "$APPIMAGE_FILE" --headless \
        --run-script "$PWD/packaging/ocr-models-check.js" $arg --script-output "$work/$mode.txt" || true
    fi
    if [ "$(tail -n 1 "$work/$mode.txt")" != "[done]" ]; then
      echo "[FAIL] text recognition engine in the $kind (models $mode):"
      cat "$work/$mode.txt"
      exit 1
    fi
    echo "[PASS] $kind, models $mode: $(tail -n 2 "$work/$mode.txt" | head -n 1)"
  done
}
echo '== FLATPAK TEXT RECOGNITION ENGINE =='
ocr_package_check flatpak
echo '== APPIMAGE TEXT RECOGNITION ENGINE =='
ocr_package_check appimage
echo '== FLATPAK MCP SUITE =='
nice -n 10 flatpak run --user --devel --command=bash com.rtsoft.patchy -c 'cd "$HOME/patchy/src" && .deps/mcp-client-flatpak/bin/python tests/mcp_client_tests.py /app/bin/patchy-mcp'
echo '== SEPARATE SANDBOX ATTACHMENT =='
nice -n 10 "$PYTHON" tests/flatpak_mcp_tests.py

echo '== APPIMAGE CLEAN-DISTRO CONTAINERS =='
nice -n 10 bash packaging/linux/appimage/test-appimage.sh "$APPIMAGE_FILE"
echo '== APPIMAGE MCP SUITE (patchy-mcp symlink) =='
# The suite finds the app beside the connector (matching_app), so a wrapper named patchy
# runs the same AppImage.
mkdir -p build/appimage-mcp
ln -sf "$APPIMAGE_FILE" build/appimage-mcp/patchy-mcp
printf '#!/bin/sh\nexec "%s" "$@"\n' "$APPIMAGE_FILE" > build/appimage-mcp/patchy
chmod +x build/appimage-mcp/patchy
nice -n 10 "$PYTHON" tests/mcp_client_tests.py build/appimage-mcp/patchy-mcp
echo '== APPIMAGE ATTACH ACROSS LAUNCHES =='
nice -n 10 "$PYTHON" tests/appimage_mcp_tests.py "$APPIMAGE_FILE"
if [ "$APPIMAGE_SUITES_HERE" = 1 ]; then
  echo '== APPIMAGE TOOLCHAIN FULL SUITES =='
  nice -n 10 bash packaging/linux/make-appimage.sh --tests
else
  echo '== APPIMAGE TOOLCHAIN FULL SUITES: not run here, a second host runs them =='
fi
echo '== ALL LINUX RELEASE CHECKS PASSED =='
# end of script (a comment absorbs a carriage return a Windows pipe may append)
