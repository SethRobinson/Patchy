# Shared by the macOS build and packaging scripts (sourced, not run; bash 3.2 and POSIX sh).
# One build is one architecture (docs/platform.md, "Intel Mac test build"): arm64 for
# releases, x86_64 for the Intel test build that is cross-compiled on an Apple silicon host.
# Keep in sync with cmake/patchy_mac_arch.cmake.

# patchy_mac_arch: the architecture a setup script builds for: PATCHY_MAC_ARCH when set,
# else the host's. Refuses anything but arm64 and x86_64.
patchy_mac_arch() {
  patchy_mac_arch_value="${PATCHY_MAC_ARCH:-$(uname -m)}"
  case "$patchy_mac_arch_value" in
    arm64|x86_64) printf '%s\n' "$patchy_mac_arch_value" ;;
    *) echo "unsupported macOS architecture '$patchy_mac_arch_value' (arm64 or x86_64)" >&2; return 1 ;;
  esac
}

# patchy_mac_arch_suffix <arch>: the suffix of that architecture's folders in .deps. The
# arm64 folders keep the names they had before a second architecture existed.
patchy_mac_arch_suffix() {
  case "$1" in
    arm64) printf '' ;;
    x86_64) printf '%s' "-x86_64" ;;
    *) echo "unsupported macOS architecture '$1' (arm64 or x86_64)" >&2; return 1 ;;
  esac
}

# patchy_mac_arch_of_build <build dir>: the architecture a configured build tree targets:
# its cached CMAKE_OSX_ARCHITECTURES, else the host's.
patchy_mac_arch_of_build() {
  patchy_mac_arch_cached=""
  if [ -f "$1/CMakeCache.txt" ]; then
    patchy_mac_arch_cached=$(sed -n 's/^CMAKE_OSX_ARCHITECTURES:[A-Z]*=//p' "$1/CMakeCache.txt" | head -1)
  fi
  PATCHY_MAC_ARCH="${patchy_mac_arch_cached:-$(uname -m)}" patchy_mac_arch
}
