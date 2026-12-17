#pragma once

// Shows a file selected in the desktop's file manager (Linux, compiled only when Qt D-Bus is
// available; PATCHY_HAVE_QT_DBUS). Opening the folder through QDesktopServices, as Linux did
// before, selects nothing (GitHub issue 861). Outside a sandbox the file manager itself is
// asked through org.freedesktop.FileManager1.ShowItems (Dolphin, Nautilus, Nemo, Thunar and
// Caja implement it); the Flatpak may not talk to that name, so it asks the desktop portal's
// OpenURI.OpenDirectory, which does the same on the host. docs/platform-sites.md.

#include <QDBusConnection>
#include <QDBusMessage>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace patchy::ui {

enum class FileRevealMethod {
  FileManager,  // org.freedesktop.FileManager1.ShowItems
  Portal,       // org.freedesktop.portal.OpenURI.OpenDirectory
};

// The portal inside the Flatpak (FLATPAK_ID is set), the file manager elsewhere.
[[nodiscard]] FileRevealMethod file_reveal_method();

// ShowItems(as uris, s startup_id) for one absolute local path.
[[nodiscard]] QDBusMessage file_manager_show_items_call(const QString& path);

// OpenDirectory(s parent_window, h fd, a{sv} options), the descriptor open on the file itself
// so the portal finds its host path. nullopt when the file cannot be opened.
[[nodiscard]] std::optional<QDBusMessage> portal_open_directory_call(const QString& path, const QString& handle_token);

// Asks `method` over `bus` to show the file at the absolute local `path` selected, without
// waiting for the answer. `fallback` runs on the GUI thread, at most once, when nothing
// answers or the answer is an error (at once when the call cannot be sent); it is dropped
// when `context` is destroyed first.
void reveal_file_in_file_manager(QObject* context, QDBusConnection bus, FileRevealMethod method, const QString& path,
                                 std::function<void()> fallback);

// One portal request: its Response reports a failure the method's own reply cannot. Public only
// because QDBusConnection::connect needs a moc'd slot.
class FileRevealRequest final : public QObject {
  Q_OBJECT

public:
  FileRevealRequest(QObject* context, std::function<void()> fallback);

  void finish(bool shown);

public slots:
  // org.freedesktop.portal.Request.Response(u response, a{sv} results): 0 is success, 1 the
  // user cancelled (a file manager chooser), 2 another failure.
  void response(uint code, const QVariantMap& results);

private:
  std::function<void()> fallback_;
  bool finished_{false};
};

}  // namespace patchy::ui
