#!/bin/sh
# Qt PDF in the Flatpak (packaging/linux/README.md, "Qt PDF"). The KDE runtime has no Qt PDF,
# so the manifest starts from Flathub's io.qt.qtwebengine.BaseApp (its `base`), whose /app
# holds QtWebEngine and Qt PDF built for this runtime's Qt. Only Qt PDF ships:
#   baseapp-qtpdf.sh record   the manifest's first module: lists every file the base app put
#                             in /app (with a SHA-256 or link target), installs the Qt PDF
#                             license notices, and keeps this script for the step below
#   baseapp-qtpdf.sh drop     the manifest's cleanup-commands: deletes every listed file but
#                             the libQt6Pdf runtime library, then the folders that are left
#                             empty, then the list (the next two commands remove this script
#                             and its folder). A listed file a later module replaced is an
#                             error (a module installed over the base app).
set -eu
STATE=/app/.patchy-baseapp
LIST=$STATE/files.txt
LICENSES=/app/share/licenses/com.rtsoft.patchy
TAB=$(printf '\t')

fail() { echo "ERROR: baseapp-qtpdf.sh: $*" >&2; exit 1; }

# The Qt PDF runtime library (the soname link and the versioned file, in /app/lib and in
# the base's lib/<triplet>). The unversioned .so development links are not kept.
keep() {
  case "$1" in
    /app/lib/libQt6Pdf.so.*|/app/lib/*-linux-gnu/libQt6Pdf.so.*) return 0 ;;
  esac
  return 1
}

# One listed path's kind and identity, tab-separated: a link's target, a file's SHA-256.
describe() {
  if [ -L "$1" ]; then printf 'l\t%s' "$(readlink "$1")"
  elif [ -d "$1" ]; then printf 'd\t-'
  elif [ -f "$1" ]; then printf 'f\t%s' "$(sha256sum "$1" | cut -d' ' -f1)"
  else printf 'o\t-'
  fi
}

case "${1:-}" in
record)
  [ ! -e "$STATE" ] || fail "$STATE already exists (record runs once, as the first module)"
  set -- /app/lib/*-linux-gnu/libQt6Pdf.so.6
  [ -e "$1" ] || fail "the base app has no Qt PDF (/app/lib/<triplet>/libQt6Pdf.so.6)"
  set -- /app/lib/sbom/qtpdf-*.spdx
  SPDX=$1
  [ -f "$SPDX" ] || fail "the base app has no Qt PDF SPDX notice (/app/lib/sbom/qtpdf-*.spdx)"
  [ -f /app/manifest.json ] || fail "the base app has no /app/manifest.json"
  CHROMIUM_LICENSE=/app/share/licenses/io.qt.qtwebengine.BaseApp/qt6-qtwebengine/LICENSE.Chromium
  [ -f "$CHROMIUM_LICENSE" ] || fail "the base app has no $CHROMIUM_LICENSE"
  mkdir -p "$STATE"
  find /app -mindepth 1 -path "$STATE" -prune -o -print | LC_ALL=C sort | while IFS= read -r path; do
    printf '%s\t%s\n' "$(describe "$path")" "$path"
  done > "$LIST.tmp"
  mv "$LIST.tmp" "$LIST"
  grep -q "${TAB}/app/lib/libQt6Pdf.so.6\$" "$LIST" || fail "the base app has no /app/lib/libQt6Pdf.so.6 link"
  install -m755 "$0" "$STATE/baseapp-qtpdf.sh"
  # The Qt PDF notices (docs/legal-licensing.md, "Qt PDF in the Flatpak"): Qt's SPDX document
  # for the module (as Windows and macOS ship it), the Chromium license the base app ships
  # for qtwebengine, the base app's own manifest, which names the exact qtwebengine commit
  # and the patches it applies, and where the source is.
  install -Dm644 "$SPDX" "$LICENSES/qt/$(basename "$SPDX")"
  install -Dm644 "$CHROMIUM_LICENSE" "$LICENSES/qtpdf-LICENSE.Chromium.txt"
  install -Dm644 /app/manifest.json "$LICENSES/qtpdf-baseapp-manifest.json"
  install -Dm644 qtpdf-SOURCES.txt "$LICENSES/qtpdf-SOURCES.txt"
  echo "baseapp-qtpdf.sh: recorded $(wc -l < "$LIST") base app paths"
  ;;
drop)
  [ -f "$LIST" ] || fail "no $LIST (the record module did not run)"
  removed=0
  # Files and links first, then folders deepest first, so only folders the base made and
  # nothing else uses are removed.
  while IFS=$TAB read -r kind identity path; do
    case "$path" in /app/?*) ;; *) fail "unexpected path in $LIST: $path" ;; esac
    [ "$kind" != d ] || continue
    keep "$path" && continue
    [ -e "$path" ] || [ -L "$path" ] || continue
    now=$(describe "$path")
    [ "$now" = "$kind$TAB$identity" ] || fail "$path is no longer the base app's file (a module installed over it)"
    rm -f -- "$path"
    removed=$((removed + 1))
  done < "$LIST"
  LC_ALL=C sort -r -t "$TAB" -k3 "$LIST" | while IFS=$TAB read -r kind identity path; do
    if [ "$kind" = d ] && [ -d "$path" ] && [ ! -L "$path" ]; then
      rmdir --ignore-fail-on-non-empty -- "$path"
    fi
  done
  for lib in /app/lib/libQt6Pdf.so.6 /app/lib/*-linux-gnu/libQt6Pdf.so.6; do
    [ -e "$lib" ] || fail "Qt PDF did not survive the cleanup: $lib"
  done
  # This script and its folder go in the manifest's next cleanup-commands: deleting the
  # running script here would leave a .fuse_hidden file behind under flatpak-builder's
  # rofiles-fuse, and the folder would not be empty.
  rm -f -- "$LIST"
  echo "baseapp-qtpdf.sh: removed $removed base app files; kept Qt PDF"
  ;;
*)
  fail "usage: baseapp-qtpdf.sh record|drop"
  ;;
esac
