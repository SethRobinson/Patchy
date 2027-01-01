# Sourced by the scripts that build or run build/linux-flatpak-qt in the Flatpak SDK
# (docs/linux-testing.md).
#
#   patchy_flatpak_sdk <repository root>
#     sets PATCHY_SDK_REF  the manifest's sdk//runtime-version (org.kde.Sdk//6.12)
#     Returns non-zero with a message when the manifest or the SDK is missing, or the SDK has
#     no Qt PDF (the KDE runtime carries it since 6.12: packaging/linux/README.md, "Qt PDF")
#     or not Qt's own translations of Patchy's languages (there too, "Qt's translations").
patchy_flatpak_sdk() {
  local root="${1:?patchy_flatpak_sdk needs the repository root}" manifest sdk version files
  local catalog languages="" missing subpaths
  manifest="$root/packaging/linux/flatpak/com.rtsoft.patchy.yml"
  [ -f "$manifest" ] || { echo "ERROR: no Flatpak manifest at $manifest" >&2; return 1; }
  sdk=$(sed -nE 's/^sdk:[[:space:]]*([A-Za-z0-9._-]+).*$/\1/p' "$manifest" | head -1)
  version=$(sed -nE "s/^runtime-version:[[:space:]]*'?([0-9.]+)'?.*$/\1/p" "$manifest" | head -1)
  if [ -z "$sdk" ] || [ -z "$version" ]; then
    echo "ERROR: could not read sdk and runtime-version from $manifest" >&2
    return 1
  fi
  PATCHY_SDK_REF="$sdk//$version"
  if ! flatpak info --user "$PATCHY_SDK_REF" >/dev/null 2>&1; then
    echo "ERROR: $PATCHY_SDK_REF is not installed. Install it with:" >&2
    echo "  flatpak install --user -y flathub $PATCHY_SDK_REF" >&2
    return 1
  fi
  files="$(flatpak info --user --show-location "$PATCHY_SDK_REF")/files"
  if ! compgen -G "$files/lib/*-linux-gnu/libQt6Pdf.so.6" >/dev/null; then
    echo "ERROR: $PATCHY_SDK_REF has no Qt PDF (KDE runtimes before 6.12 do not carry it)" >&2
    return 1
  fi
  # Since 6.12 these files are links into the SDK's Locale extension, of which Flatpak installs
  # only the machine's own languages. CMake leaves a missing one out of the build.
  for catalog in "$root"/translations/patchy_*.ts; do
    catalog=${catalog##*/patchy_}
    [ "$catalog" = en.ts ] || languages="$languages ${catalog%.ts}"
  done
  # </dev/null: verify-linux.sh is itself piped in over ssh, and flatpak would read the rest of it.
  # shellcheck disable=SC2016,SC2086 # expanded in the sandbox; plain language codes
  missing=$(flatpak run --user --command=sh "$PATCHY_SDK_REF" -c \
    'for l in "$@"; do [ -s "/usr/translations/qtbase_$l.qm" ] || printf " %s" "$l"; done' sh $languages </dev/null) || missing=" (not readable)"
  if [ -n "$missing" ]; then
    subpaths=$(for catalog in en $languages; do printf -- '--subpath=/%s\n' "${catalog%%_*}"; done | sort -u | tr '\n' ' ')
    echo "ERROR: $PATCHY_SDK_REF lacks Qt's own translations for:$missing. Install them with:" >&2
    echo "  flatpak update --user -y ${subpaths}$sdk.Locale//$version" >&2
    return 1
  fi
}
