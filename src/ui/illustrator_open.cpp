#include "ui/illustrator_open.hpp"

#include "formats/illustrator_file.hpp"
#include "ui/pdf_import.hpp"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QObject>

#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace patchy::ui {
namespace {

formats::IllustratorFileKind kind_of_file(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return formats::IllustratorFileKind::Other;  // the open itself reports an unreadable file
  }
  // The first bytes settle everything but which kind of PDF this is.
  const QByteArray head = file.read(2048);
  const auto head_kind = formats::classify_illustrator_file_head(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(head.constData()),
                                    static_cast<std::size_t>(head.size())));
  if (head_kind != formats::IllustratorFileKind::Pdf) {
    return head_kind;
  }
  const QByteArray rest = file.readAll();
  std::vector<std::uint8_t> bytes;
  bytes.reserve(static_cast<std::size_t>(head.size() + rest.size()));
  const auto append = [&bytes](const QByteArray& part) {
    const auto* data = reinterpret_cast<const std::uint8_t*>(part.constData());
    bytes.insert(bytes.end(), data, data + part.size());
  };
  append(head);
  append(rest);
  return formats::classify_illustrator_file(std::move(bytes));
}

// What the file named .ai at `path` holds; nullopt for any other name or no file.
std::optional<formats::IllustratorFileKind> illustrator_kind(const QString& path) {
  const QFileInfo info(path);
  if (!is_illustrator_extension(info.suffix()) || !info.isFile()) {
    return std::nullopt;
  }
  struct Answer {
    QString path;
    qint64 size{-1};
    QDateTime modified;
    formats::IllustratorFileKind kind{formats::IllustratorFileKind::Other};
  };
  static std::mutex mutex;
  static Answer last;
  const std::scoped_lock lock(mutex);
  if (last.path != info.absoluteFilePath() || last.size != info.size() || last.modified != info.lastModified()) {
    last = Answer{info.absoluteFilePath(), info.size(), info.lastModified(), kind_of_file(path)};
  }
  return last.kind;
}

}  // namespace

bool illustrator_name_on_other_content(const QString& path) {
  return illustrator_kind(path) == formats::IllustratorFileKind::Other;
}

QString unreadable_illustrator_file_reason(const QString& path) {
  const auto kind = illustrator_kind(path);
  if (!kind.has_value()) {
    return {};
  }
  switch (*kind) {
    case formats::IllustratorFileKind::PdfWithoutContent:
      return QObject::tr("This Illustrator file was saved without PDF content, so it holds nothing Patchy can read. "
                         "Open it in Illustrator and save it again with \"Create PDF Compatible File\" turned on.");
    case formats::IllustratorFileKind::PostScript:
      return QObject::tr("This file was saved by Illustrator 8 or older, in a PostScript format that Patchy does "
                         "not open. Save it again from Illustrator 9 or later, or as a PDF.");
    case formats::IllustratorFileKind::Pdf:
    case formats::IllustratorFileKind::Other: break;
  }
  return {};
}

}  // namespace patchy::ui
