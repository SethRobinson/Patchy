#pragma once

// Which version of a file on disk something was made from: its size and modified time. Cheap
// (one stat, no read), so it cannot tell two versions of the same size apart when the time
// is the same too: a tool that puts the old time back, or a second write within the file
// system's time step. Users: DocumentSession::disk_stamp and the Home Screen's thumbnails.

#include <QDateTime>
#include <QFileInfo>
#include <QString>
#include <QtGlobal>

#include <optional>

namespace patchy::ui {

struct FileStamp {
  qint64 bytes{0};
  qint64 modified_ms{0};

  friend bool operator==(const FileStamp&, const FileStamp&) = default;
};

[[nodiscard]] inline FileStamp stamp_of(const QFileInfo& info) {
  return {info.size(), info.lastModified().toMSecsSinceEpoch()};
}

// Nothing for a path that is empty, missing or not a file. This stats `path`, which on Windows
// signs in to the server a network path names (docs/smart-object-editing.md, "Network links"):
// call it only for a file Patchy is opening or has just written because the user asked.
[[nodiscard]] inline std::optional<FileStamp> file_stamp(const QString& path) {
  const QFileInfo info(path);
  if (path.isEmpty() || !info.isFile()) {
    return std::nullopt;
  }
  return stamp_of(info);
}

}  // namespace patchy::ui
