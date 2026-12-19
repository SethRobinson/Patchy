// Writes <folder>/<id>.cube for every built-in Color Lookup look (docs/builtin-luts.md).
// Run through scripts/dev/generate-builtin-luts.ps1, which passes packaging/luts. The
// tables come straight from the formulas in src/core/builtin_color_lookups.cpp.

#include "core/builtin_color_lookups.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: patchy_write_builtin_luts <folder>\n");
    return 2;
  }
  const std::filesystem::path folder(argv[1]);
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  for (const auto& look : patchy::builtin_color_lookups()) {
    const auto text = patchy::builtin_color_lookup_cube_text(look);
    const auto path = folder / patchy::builtin_color_lookup_file_name(look);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
      std::fprintf(stderr, "could not write %s\n", patchy::builtin_color_lookup_file_name(look).c_str());
      return 1;
    }
    std::printf("%s (%zu bytes)\n", patchy::builtin_color_lookup_file_name(look).c_str(), text.size());
  }
  return 0;
}
