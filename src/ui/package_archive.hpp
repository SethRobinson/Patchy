#pragma once

// Rules every zip package Patchy installs or loads shares: theme packages
// (theme_package.hpp) and script packages (script_install.hpp). A path inside a
// package must stay inside it, and a package is read whole into memory under fixed
// limits, so a hostile archive can neither climb out nor exhaust memory.

#include <QByteArray>
#include <QString>
#include <QtGlobal>

#include <string>

namespace patchy::ui {

struct PackageArchiveLimits {
  qint64 max_package_bytes = 64LL * 1024 * 1024;  // a zip file as stored (also the download cap)
  qint64 max_entry_bytes = 16LL * 1024 * 1024;    // one file inside
  qint64 max_total_bytes = 64LL * 1024 * 1024;    // everything read from one package
  int max_entries = 2048;                         // files read from one package
};

// A package-relative path that stays inside the package: no "..", no absolute or
// drive path, no backslash, not empty.
[[nodiscard]] bool is_safe_package_path(const QString& path);
// A zip entry name (UTF-8, as stored) that passes both the zip reader's lookup rule
// (formats::safe_zip_entry_path) and is_safe_package_path.
[[nodiscard]] bool is_safe_package_zip_entry(const std::string& name);
// True when `bytes` start with a zip signature (a local file header, or the end
// record of an empty archive): content decides, never the file name.
[[nodiscard]] bool looks_like_zip(const QByteArray& bytes);

}  // namespace patchy::ui
