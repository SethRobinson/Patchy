#include "ui/open_font_install.hpp"

#include "support/atomic_file_write.hpp"
#include "ui/font_face_name_index.hpp"
#include "ui/qt_paths.hpp"
#include "ui/user_fonts.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>

#ifdef Q_OS_WIN
#include <QSettings>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <QProcess>
#include <QStandardPaths>
#endif

#include <cstdint>
#include <exception>
#include <span>
#include <utility>
#include <vector>

namespace patchy::ui::open_fonts {
namespace {

std::optional<FontInstallTarget>& test_target() {
  static std::optional<FontInstallTarget> target;
  return target;
}

// How the system names a font file's entry: its faces' full names and the kind of outlines.
QString face_title(const QString& file_name, const QByteArray& bytes) {
  QStringList names;
  for (const auto& face : font_file_face_names(bytes)) {
    auto name = face.full_name.trimmed();
    if (name.isEmpty()) {
      name = (face.family + QLatin1Char(' ') + face.subfamily).trimmed();
    }
    if (!name.isEmpty() && !names.contains(name)) {
      names.push_back(name);
    }
  }
  auto title = names.isEmpty() ? QFileInfo(file_name).completeBaseName() : names.join(QStringLiteral(" & "));
  // A registry value name: QSettings reads both slashes as a key separator.
  title.replace(QLatin1Char('/'), QLatin1Char(' ')).replace(QLatin1Char('\\'), QLatin1Char(' '));
  return title + (file_name.endsWith(QLatin1String(".otf"), Qt::CaseInsensitive) ? QStringLiteral(" (OpenType)")
                                                                              : QStringLiteral(" (TrueType)"));
}

bool plain_file_name(const QString& name) {
  return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") &&
         !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\')) && !name.contains(QLatin1Char(':'));
}

std::optional<QByteArray> read_whole_file(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return std::nullopt;
  }
  return file.readAll();
}

#ifdef Q_OS_WIN
// The key Windows itself fills when a font is installed without elevation: value name = the
// faces' title, data = the file's absolute path.
QString user_fonts_registry_key() {
  return QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
}

bool same_windows_path(const QString& a, const QString& b) {
  return QDir::cleanPath(QDir::fromNativeSeparators(a)).compare(QDir::cleanPath(QDir::fromNativeSeparators(b)),
                                                                 Qt::CaseInsensitive) == 0;
}

std::optional<FontInstallTarget> system_target() {
  const auto local = qEnvironmentVariable("LOCALAPPDATA");
  if (local.isEmpty()) {
    return std::nullopt;
  }
  FontInstallTarget target;
  target.folder = QDir::cleanPath(QDir::fromNativeSeparators(local)) + QStringLiteral("/Microsoft/Windows/Fonts");
  target.entry_taken = [](const QString& path, const QString& title) {
    const QSettings fonts(user_fonts_registry_key(), QSettings::NativeFormat);
    const auto existing = fonts.value(title).toString();
    return !existing.isEmpty() && !same_windows_path(existing, path);
  };
  target.register_file = [](const QString& path, const QString& title) -> QString {
    const auto native = QDir::toNativeSeparators(path);
    QSettings fonts(user_fonts_registry_key(), QSettings::NativeFormat);
    const bool had_value = fonts.contains(title);
    if (!had_value) {
      fonts.setValue(title, native);
      fonts.sync();
      if (fonts.status() != QSettings::NoError) {
        return QStringLiteral("the registry value for %1 could not be written").arg(title);
      }
    }
    // This session's font table: without it other programs see the font only after the next sign-in.
    if (AddFontResourceW(reinterpret_cast<const wchar_t*>(native.utf16())) == 0) {
      if (!had_value) {
        fonts.remove(title);
        fonts.sync();
      }
      return QStringLiteral("AddFontResource refused %1").arg(native);
    }
    return {};
  };
  // Posted, never sent: a program that does not answer its messages cannot hold Patchy up.
  target.announce = [] { PostMessageW(HWND_BROADCAST, WM_FONTCHANGE, 0, 0); };
  return target;
}
#elif defined(Q_OS_MACOS)
std::optional<FontInstallTarget> system_target() {
  FontInstallTarget target;
  target.folder = QDir::homePath() + QStringLiteral("/Library/Fonts");  // the system watches this folder
  return target;
}
#elif defined(Q_OS_LINUX)
std::optional<FontInstallTarget> system_target() {
  // A Snap's home folder is its own, so a font put there reaches no other program.
  if (qEnvironmentVariableIsSet("SNAP")) {
    return std::nullopt;
  }
  // The Flatpak moves XDG_DATA_HOME into its own folder but is given the real home folder
  // (packaging/linux/flatpak), where fontconfig's per-user font folder is.
  const bool flatpak = qEnvironmentVariableIsSet("FLATPAK_ID");
  const auto data_home = flatpak ? QString() : qEnvironmentVariable("XDG_DATA_HOME");
  FontInstallTarget target;
  target.folder = (QDir::isAbsolutePath(data_home) ? QDir::cleanPath(data_home)
                                                   : QDir::homePath() + QStringLiteral("/.local/share")) +
                  QStringLiteral("/fonts");
  if (!flatpak) {
    // Other programs find the files without it; the cache only saves each of them a scan. Detached:
    // a slow cache run never holds Patchy up.
    target.announce = [folder = target.folder] {
      if (const auto tool = QStandardPaths::findExecutable(QStringLiteral("fc-cache")); !tool.isEmpty()) {
        (void)QProcess::startDetached(tool, {folder});
      }
    };
  }
  return target;
}
#else
std::optional<FontInstallTarget> system_target() { return std::nullopt; }
#endif

FontInstallResult failed(InstallFailure failure, QString error) {
  return {InstallState::failed, failure, std::move(error)};
}

}  // namespace

std::optional<FontInstallTarget> font_install_target() {
  if (test_target().has_value()) {
    return test_target();
  }
  // The suites and --headless runs never reach the real font folder by themselves.
  const auto platform = QGuiApplication::platformName();
  if (platform == QLatin1String("offscreen") || platform == QLatin1String("minimal")) {
    return std::nullopt;
  }
  return system_target();
}

void set_font_install_target_for_testing(std::optional<FontInstallTarget> target) {
  test_target() = std::move(target);
}

FontInstallResult install_open_font_family(const CatalogFamily& family) {
  const auto target = font_install_target();
  const auto source_folder = user_fonts::open_font_folder_path(family.folder);
  if (!target.has_value() || target->folder.isEmpty() || source_folder.isEmpty() || family.fonts.empty()) {
    return failed(InstallFailure::disk, QStringLiteral("no font folder to install into"));
  }
  struct Item {
    QString path;
    QString title;
    QByteArray bytes;
    bool present{false};  // the same bytes are there already
  };
  std::vector<Item> items;
  // Everything is checked before anything is copied: a family is never installed in part because
  // one of its files would replace another font.
  for (const auto& font : family.fonts) {
    if (!plain_file_name(font.name)) {
      return failed(InstallFailure::disk, QStringLiteral("not a plain file name: %1").arg(font.name));
    }
    auto bytes = read_whole_file(source_folder + QLatin1Char('/') + font.name);
    if (!bytes.has_value() || bytes->isEmpty()) {
      return failed(InstallFailure::disk, QStringLiteral("could not read %1 from Patchy's fonts").arg(font.name));
    }
    Item item;
    item.path = target->folder + QLatin1Char('/') + font.name;
    item.title = face_title(font.name, *bytes);
    const QFileInfo existing(item.path);
    if (existing.exists() || existing.isSymLink()) {
      // Whatever is there stays: a different font under this name is somebody's own.
      const auto there = existing.isFile() && existing.size() == bytes->size() ? read_whole_file(item.path)
                                                                               : std::nullopt;
      if (!there.has_value() || *there != *bytes) {
        return failed(InstallFailure::name_taken,
                      QStringLiteral("a different %1 is in the font folder").arg(font.name));
      }
      item.present = true;
    }
    if (target->entry_taken && target->entry_taken(item.path, item.title)) {
      return failed(InstallFailure::name_taken,
                    QStringLiteral("the system entry \"%1\" belongs to another file").arg(item.title));
    }
    item.bytes = std::move(*bytes);
    items.push_back(std::move(item));
  }

  if (!QDir().mkpath(target->folder)) {
    return failed(InstallFailure::disk, QStringLiteral("could not make the font folder"));
  }
  QStringList copied;
  const auto remove_copies = [&copied] {
    for (const auto& path : std::as_const(copied)) {
      QFile::remove(path);
    }
    copied.clear();
  };
  for (const auto& item : items) {
    if (item.present) {
      continue;
    }
    try {
      const std::span<const std::uint8_t> span(reinterpret_cast<const std::uint8_t*>(item.bytes.constData()),
                                               static_cast<std::size_t>(item.bytes.size()));
      write_file_bytes_atomically(to_filesystem_path(item.path), span, "open", "write");
    } catch (const std::exception& error) {
      remove_copies();
      return failed(InstallFailure::disk, QStringLiteral("could not copy %1: %2")
                                              .arg(QFileInfo(item.path).fileName(), QString::fromUtf8(error.what())));
    }
    copied.push_back(item.path);
  }
  const bool copied_any = !copied.isEmpty();
  if (target->register_file) {
    for (const auto& item : items) {
      if (const auto problem = target->register_file(item.path, item.title); !problem.isEmpty()) {
        // The files the system took stay installed; the one it refused and those after it go.
        remove_copies();
        return failed(InstallFailure::not_registered, problem);
      }
      copied.removeAll(item.path);
    }
  }
  return {copied_any ? InstallState::installed : InstallState::already_installed, InstallFailure::none, {}};
}

void announce_font_installs() {
  if (const auto target = font_install_target(); target.has_value() && target->announce) {
    target->announce();
  }
}

}  // namespace patchy::ui::open_fonts
