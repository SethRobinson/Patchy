# The macOS architecture this build targets (docs/platform.md, "Intel Mac test build"):
# CMAKE_OSX_ARCHITECTURES when a preset sets it (mac-x86_64-release, built on an Apple
# silicon host), else the host's own. The dependencies in .deps are single-architecture
# (libomp, the patched cocoa plugin, GEGL, ONNX Runtime), so one build is one architecture
# and a universal build is refused here instead of failing at link or at run time.
#
# PATCHY_MAC_ARCH_SUFFIX names the per-architecture folders in .deps. The arm64 folders keep
# the names they had before a second architecture existed, so the suffix is empty for arm64.
# Keep in sync with scripts/mac-arch.sh.
if(APPLE)
  if(CMAKE_OSX_ARCHITECTURES)
    list(LENGTH CMAKE_OSX_ARCHITECTURES patchy_mac_arch_count)
    if(NOT patchy_mac_arch_count EQUAL 1)
      message(FATAL_ERROR "CMAKE_OSX_ARCHITECTURES is \"${CMAKE_OSX_ARCHITECTURES}\": Patchy builds one "
                          "macOS architecture per build tree (its .deps libraries are single-architecture).")
    endif()
    set(PATCHY_MAC_ARCH "${CMAKE_OSX_ARCHITECTURES}")
  else()
    set(PATCHY_MAC_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
  endif()
  if(PATCHY_MAC_ARCH STREQUAL "arm64")
    set(PATCHY_MAC_ARCH_SUFFIX "")
  elseif(PATCHY_MAC_ARCH STREQUAL "x86_64")
    set(PATCHY_MAC_ARCH_SUFFIX "-x86_64")
  else()
    message(FATAL_ERROR "Unsupported macOS architecture \"${PATCHY_MAC_ARCH}\" (arm64 or x86_64).")
  endif()
  message(STATUS "macOS architecture: ${PATCHY_MAC_ARCH}")
endif()
