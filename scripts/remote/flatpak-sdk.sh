# Sourced by the scripts that build or run build/linux-flatpak-qt in the Flatpak SDK
# (docs/linux-testing.md, "Qt PDF in the SDK"). The SDK has no Qt PDF; the Flatpak takes it
# from the manifest's base app (packaging/linux/README.md, "Qt PDF"), so the SDK runs get the
# same library through flatpak run --app-path.
#
#   patchy_flatpak_sdk <repository root>
#     sets PATCHY_SDK_REF       the manifest's sdk//runtime-version (org.kde.Sdk//6.11)
#          PATCHY_SDK_APP_PATH  a prefix that holds only Qt PDF from the installed base app
#                               (its library, headers and CMake package), staged once per base
#                               app commit in <root>/.deps/flatpak-qtpdf/<arch>-<commit>/;
#                               pass it as --app-path so it is /app, as Qt PDF is in the
#                               Flatpak, and nothing else of the base app is (QtWebEngine,
#                               its PDF image format plugin)
#     Returns non-zero with a message when the manifest, the SDK or the base app is missing.
patchy_flatpak_sdk() {
  local root="${1:?patchy_flatpak_sdk needs the repository root}" manifest sdk version base base_version
  local ref location commit arch stages stage tmp
  manifest="$root/packaging/linux/flatpak/com.rtsoft.patchy.yml"
  [ -f "$manifest" ] || { echo "ERROR: no Flatpak manifest at $manifest" >&2; return 1; }
  sdk=$(sed -nE 's/^sdk:[[:space:]]*([A-Za-z0-9._-]+).*$/\1/p' "$manifest" | head -1)
  version=$(sed -nE "s/^runtime-version:[[:space:]]*'?([0-9.]+)'?.*$/\1/p" "$manifest" | head -1)
  base=$(sed -nE 's/^base:[[:space:]]*([A-Za-z0-9._-]+).*$/\1/p' "$manifest" | head -1)
  base_version=$(sed -nE "s/^base-version:[[:space:]]*'?([0-9.]+)'?.*$/\1/p" "$manifest" | head -1)
  if [ -z "$sdk" ] || [ -z "$version" ] || [ -z "$base" ] || [ -z "$base_version" ]; then
    echo "ERROR: could not read sdk, runtime-version, base and base-version from $manifest" >&2
    return 1
  fi
  PATCHY_SDK_REF="$sdk//$version"
  ref="$base//$base_version"
  if ! flatpak info --user "$ref" >/dev/null 2>&1; then
    echo "ERROR: the base app $ref (Qt PDF for the SDK runs) is not installed. Install it with:" >&2
    echo "  flatpak install --user -y flathub $ref" >&2
    return 1
  fi
  location="$(flatpak info --user --show-location "$ref")/files"
  commit=$(flatpak info --user --show-commit "$ref")
  arch=$(flatpak --default-arch)
  stages="$root/.deps/flatpak-qtpdf"
  stage="$stages/$arch-$commit"
  if [ ! -f "$stage/.complete" ]; then
    mkdir -p "$stages"
    tmp=$(mktemp -d "$stages/.staging-XXXXXX")
    # Exactly what Qt6Pdf's CMake package and the linked program use (Qt6PdfTargets.cmake
    # names the headers, the metatypes file and the library).
    (cd "$location" && cp -a --parents include/QtPdf lib/metatypes/qt6pdf_metatypes.json \
      lib/*-linux-gnu/cmake/Qt6Pdf lib/*-linux-gnu/cmake/Qt6PdfPrivate \
      lib/*-linux-gnu/libQt6Pdf.so* lib/libQt6Pdf.so* "$tmp/") \
      || { echo "ERROR: could not stage Qt PDF from $location" >&2; return 1; }
    printf '%s %s\n' "$ref" "$commit" > "$tmp/.complete"
    if mv -T "$tmp" "$stage" 2>/dev/null; then
      echo "== staged Qt PDF from $ref ($commit) in $stage ==" >&2
    elif [ -f "$stage/.complete" ]; then
      # Another run staged the same commit first: keep its copy, drop this one.
      case "$tmp" in "$stages"/.staging-?*) rm -rf -- "$tmp" ;; esac
    else
      echo "ERROR: could not move the Qt PDF stage into $stage" >&2
      return 1
    fi
  fi
  PATCHY_SDK_APP_PATH=$stage
}
