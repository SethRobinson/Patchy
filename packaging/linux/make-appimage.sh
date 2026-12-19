#!/usr/bin/env bash
# Builds the Linux AppImage in build/package (docs/appimage.md):
#   Patchy-<version>-x86_64.AppImage          published as PatchyLinux.AppImage
#   Patchy-<version>-x86_64.AppImage.zsync    published as PatchyLinux.AppImage.zsync
# Everything compiles inside an Ubuntu 22.04 container (appimage/Containerfile), so the
# AppImage runs on 22.04 and every newer distro; the container's build half is
# appimage/build-in-container.sh. Afterwards the AppImage is smoke-checked here on the host
# through a real FUSE mount.
#   make-appimage.sh            build the AppImage
#   make-appimage.sh --tests [filter]
#                               build the tests on the AppImage toolchain (gcc-12, Qt 6.8.3)
#                               and run both suites offscreen; no AppImage is written
#   make-appimage.sh --warncheck [--clean]
#                               the warning check (scripts/remote/warncheck.sh) of the
#                               linux-appimage preset on that toolchain; no AppImage is written
# Prerequisite (one-time, needs sudo): sudo apt-get install -y podman uidmap
# The image is built on first use and rebuilt whenever the Containerfile or
# scripts/setup-ai-deps.sh changes (its tag is their hash).
set -euo pipefail
cd "$(dirname "$0")"

# Absolute and checked: the rm lines below build on it (AGENTS.md, destructive deletes).
ROOT=$(cd ../.. && pwd)
[ -n "$ROOT" ] && [ -f "$ROOT/CMakeLists.txt" ] || { echo "ERROR: could not find the repository root" >&2; exit 1; }
command -v podman >/dev/null || { echo "ERROR: podman is not installed (sudo apt-get install -y podman uidmap)" >&2; exit 1; }

MODE=package
FILTER=""
if [ "${1:-}" = "--tests" ]; then
  MODE=tests
  FILTER="${2:-}"
elif [ "${1:-}" = "--warncheck" ]; then
  # The warning check (scripts/remote/warncheck.sh) on this toolchain; FILTER carries "clean".
  MODE=warncheck
  case "${2:-}" in "") ;; --clean) FILTER=clean ;; *) echo "ERROR: unknown argument ${2}" >&2; exit 2 ;; esac
fi

VERSION=$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9.]+).*$/\1/p' "$ROOT/CMakeLists.txt" | head -1)
[ -n "$VERSION" ] || { echo "ERROR: could not read the project version from CMakeLists.txt" >&2; exit 1; }

# Every core but four (at least one), so the build host stays usable. A machine that only
# builds sets PATCHY_BUILD_JOBS in ~/.patchy-build-env (docs/building.md).
if [ -f "$HOME/.patchy-build-env" ]; then . "$HOME/.patchy-build-env"; fi
JOBS=${PATCHY_BUILD_JOBS:-$(( $(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 5) - 4 ))}
[ "$JOBS" -ge 1 ] || JOBS=1

IMAGE_HASH=$(cat appimage/Containerfile "$ROOT/scripts/setup-ai-deps.sh" | sha256sum | cut -c1-16)
IMAGE="localhost/patchy-appimage-build:$IMAGE_HASH"
if ! podman image exists "$IMAGE"; then
  echo "== building the container image $IMAGE =="
  CONTEXT=$(mktemp -d "${TMPDIR:-/tmp}/patchy-appimage-context.XXXXXX")
  trap 'case "$CONTEXT" in */patchy-appimage-context.?*) rm -rf "$CONTEXT" ;; esac' EXIT
  cp appimage/Containerfile "$ROOT/scripts/setup-ai-deps.sh" "$CONTEXT/"
  # ONNX Runtime the host already downloaded, so the image builds when its upstream link is
  # gone: the Flatpak build's download cache (folders named by SHA-256, which setup-ai-deps.sh
  # checks again) and PATCHY_AI_DEPS_ARCHIVES. A missing or unpinned file is just not used.
  mkdir "$CONTEXT/ai-deps-archives"
  for archive in .flatpak-builder/downloads/*/onnxruntime-linux-x64-*.tgz \
                 ${PATCHY_AI_DEPS_ARCHIVES:+"$PATCHY_AI_DEPS_ARCHIVES"/*}; do
    if [ -f "$archive" ]; then
      echo "offering $archive to the image build"
      cp "$archive" "$CONTEXT/ai-deps-archives/"
    fi
  done
  nice -n 10 podman build --tag "$IMAGE" --file "$CONTEXT/Containerfile" "$CONTEXT"
fi

if [ "$MODE" = "package" ]; then
  mkdir -p "$ROOT/build/package"
  # Delete ALL previous AppImages up front (not just this version's): if the build fails,
  # nothing stale remains for the release scripts to pick up by accident.
  rm -f "${ROOT:?}/build/package"/Patchy-*.AppImage "${ROOT:?}/build/package"/Patchy-*.AppImage.zsync
fi

# --userns=keep-id: files the build writes belong to this user, as in a host build.
# The source is mounted read-write because the test suites write into it (test-artifacts).
# The test suites also see this host's fonts, read-only, where the container's fontconfig
# looks (/usr/local/share/fonts): several text tests depend on the installed font set, and
# the Flatpak SDK runs see the host's fonts the same way (docs/linux-testing.md).
FONT_ARGS=()
if [ "$MODE" = "tests" ] && [ -d /usr/share/fonts ]; then
  FONT_ARGS=(--volume /usr/share/fonts:/usr/local/share/fonts:ro)
fi
echo "== container build ($MODE) =="
podman run --rm --userns=keep-id --security-opt label=disable \
  --volume "$ROOT:/src" "${FONT_ARGS[@]}" --env JOBS="$JOBS" --workdir /src \
  "$IMAGE" nice -n 10 bash /src/packaging/linux/appimage/build-in-container.sh "$MODE" \
  "$( [ "$MODE" = package ] && echo "$VERSION" || echo "$FILTER" )"

[ "$MODE" = "package" ] || exit 0

APPIMAGE="$ROOT/build/package/Patchy-$VERSION-x86_64.AppImage"
[ -s "$APPIMAGE" ] || { echo "ERROR: the container did not write $APPIMAGE" >&2; exit 1; }
chmod +x "$APPIMAGE"

# The container validated the desktop file with 22.04's desktop-file-validate (what the
# AppImage catalog runs, GitHub issue 208); check it and the metainfo again with this
# host's newer tools when they are installed.
APPDIR="$ROOT/build/appimage-appdir"
if command -v desktop-file-validate >/dev/null; then
  desktop-file-validate "$APPDIR/com.rtsoft.patchy.desktop" \
    || { echo "ERROR: the AppImage's desktop file fails desktop-file-validate" >&2; exit 1; }
fi
if command -v appstreamcli >/dev/null; then
  appstreamcli validate --no-net "$APPDIR/usr/share/metainfo/com.rtsoft.patchy.metainfo.xml" \
    || { echo "ERROR: the AppImage's metainfo fails appstreamcli validate" >&2; exit 1; }
fi
# The .patchyscript type Help > Add Patchy to Applications Menu copies (docs/appimage.md).
[ -f "$APPDIR/usr/share/mime/packages/com.rtsoft.patchy.xml" ] \
  || { echo "ERROR: the AppImage carries no mime package" >&2; exit 1; }

# The same checks as inside the container, now through the AppImage runtime's own FUSE
# mount on this (newer) distro: what a user's double-click does.
echo "== host smoke check (FUSE mount) =="
SMOKE=$(mktemp -d "${TMPDIR:-/tmp}/patchy-appimage-smoke.XXXXXX")
mkdir -p "$SMOKE/settings"
echo 'console.log("headless smoke")' > "$SMOKE/smoke.js"
smoke_status=0
timeout 180 env -u APPIMAGE_EXTRACT_AND_RUN PATCHY_SETTINGS_DIR="$SMOKE/settings" PATCHY_NO_SOUND=1 \
  "$APPIMAGE" --headless --run-script "$SMOKE/smoke.js" --script-output "$SMOKE/out.txt" \
  > "$SMOKE/console.txt" 2>&1 || smoke_status=$?
if [ "$smoke_status" != "0" ] || [ "$(tail -n 1 "$SMOKE/out.txt" 2>/dev/null)" != "[done]" ]; then
  echo "ERROR: host smoke check failed (exit $smoke_status):" >&2
  cat "$SMOKE/console.txt" "$SMOKE/out.txt" >&2 2>/dev/null || true
  exit 1
fi
timeout 180 "$APPIMAGE" patchy-mcp --check
case "$SMOKE" in */patchy-appimage-smoke.?*) rm -rf "$SMOKE" ;; esac
echo "Host smoke check passed."
echo "AppImage written: $APPIMAGE"
