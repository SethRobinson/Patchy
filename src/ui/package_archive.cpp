#include "ui/package_archive.hpp"

#include "formats/zip_entry_reader.hpp"

#include <QStringList>

#include <algorithm>

namespace patchy::ui {

bool is_safe_package_path(const QString& path) {
  if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char('\\')) ||
      path.contains(QLatin1Char(':'))) {
    return false;
  }
  const auto pieces = path.split(QLatin1Char('/'));
  return std::none_of(pieces.begin(), pieces.end(), [](const QString& piece) { return piece == QStringLiteral(".."); });
}

bool is_safe_package_zip_entry(const std::string& name) {
  return formats::safe_zip_entry_path(name) && is_safe_package_path(QString::fromUtf8(name));
}

bool looks_like_zip(const QByteArray& bytes) {
  return bytes.startsWith(QByteArrayLiteral("PK\x03\x04")) || bytes.startsWith(QByteArrayLiteral("PK\x05\x06"));
}

}  // namespace patchy::ui
