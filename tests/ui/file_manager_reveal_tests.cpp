// Showing a file selected in the Linux file manager (GitHub issue 861, src/ui/file_manager_reveal.cpp):
// the D-Bus calls it sends, checked on a peer-to-peer connection that stands in for the session
// bus, and the folder fallback when nothing answers.
#include "test_harness.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"

#if PATCHY_HAVE_QT_DBUS
#include "ui/file_manager_reveal.hpp"
#include "ui/qt_paths.hpp"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServer>
#include <QDBusUnixFileDescriptor>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>

#include <sys/stat.h>

#include <optional>
#endif

#include <vector>

namespace {

#if PATCHY_HAVE_QT_DBUS
using namespace patchy::test::ui;
using patchy::ui::FileRevealMethod;

// Answers every call on its object path and keeps the last one.
class RecordingObject final : public QDBusVirtualObject {
 public:
  bool fail{false};
  std::optional<QDBusMessage> received;

  QString introspect(const QString&) const override { return {}; }
  bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override {
    received = message;
    return connection.send(fail ? message.createErrorReply(QStringLiteral("com.rtsoft.patchy.Test"), QString())
                                : message.createReply());
  }
};

bool same_file(int descriptor, const QString& path) {
  struct stat opened {};
  struct stat named {};
  return ::fstat(descriptor, &opened) == 0 && ::stat(QFile::encodeName(path).constData(), &named) == 0 &&
         opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
}

void ui_file_reveal_asks_the_file_manager_to_select_the_file() {
  QTemporaryDir root;
  CHECK(root.isValid());
  QDBusServer server(QStringLiteral("unix:tmpdir=%1").arg(QDir::tempPath()));
  CHECK(server.isConnected());
  std::optional<QDBusConnection> desktop_side;
  QObject::connect(&server, &QDBusServer::newConnection,
                   [&desktop_side](const QDBusConnection& connection) { desktop_side = connection; });
  const auto client_name = QStringLiteral("patchy_file_reveal_test");
  auto patchy_side = QDBusConnection::connectToPeer(server.address(), client_name);
  CHECK(patchy_side.isConnected());
  CHECK(process_events_until([&desktop_side] { return desktop_side.has_value(); }));
  RecordingObject file_manager;
  RecordingObject portal;
  CHECK(desktop_side->registerVirtualObject(QStringLiteral("/org/freedesktop/FileManager1"), &file_manager));
  CHECK(desktop_side->registerVirtualObject(QStringLiteral("/org/freedesktop/portal/desktop"), &portal));

  // Names a hand-built URI would break, and every script the Unicode path tests use.
  auto names = QStringList{QStringLiteral("50% #1 a&b?.png")};
  for (const auto stem : patchy::test::kUnicodePathStems) {
    names.append(patchy::ui::to_qstring(patchy::test::unicode_path_piece(stem)) + QStringLiteral(".png"));
  }
  QObject context;
  int fallbacks = 0;
  const auto fallback = [&fallbacks] { ++fallbacks; };
  for (const auto& name : names) {
    const auto path = QDir(root.path()).filePath(name);
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.close();

    file_manager.received.reset();
    patchy::ui::reveal_file_in_file_manager(&context, patchy_side, FileRevealMethod::FileManager, path, fallback);
    CHECK(process_events_until([&file_manager] { return file_manager.received.has_value(); }));
    CHECK(file_manager.received->interface() == QStringLiteral("org.freedesktop.FileManager1"));
    CHECK(file_manager.received->member() == QStringLiteral("ShowItems"));
    CHECK(file_manager.received->signature() == QStringLiteral("ass"));
    const auto uris = file_manager.received->arguments().at(0).toStringList();
    CHECK(uris.size() == 1);
    CHECK(QUrl(uris.front(), QUrl::StrictMode).toLocalFile() == path);
    CHECK(process_events_until([&context] { return context.children().isEmpty(); }));

    portal.received.reset();
    patchy::ui::reveal_file_in_file_manager(&context, patchy_side, FileRevealMethod::Portal, path, fallback);
    CHECK(process_events_until([&portal] { return portal.received.has_value(); }));
    CHECK(portal.received->interface() == QStringLiteral("org.freedesktop.portal.OpenURI"));
    CHECK(portal.received->member() == QStringLiteral("OpenDirectory"));
    CHECK(portal.received->signature() == QStringLiteral("sha{sv}"));
    const auto descriptor = portal.received->arguments().at(1).value<QDBusUnixFileDescriptor>();
    CHECK(descriptor.isValid() && same_file(descriptor.fileDescriptor(), path));
    // The method reply is not the end of a portal request; its Response is.
    auto* request = context.findChild<patchy::ui::FileRevealRequest*>();
    CHECK(request != nullptr);
    request->response(0, {});
    CHECK(process_events_until([&context] { return context.children().isEmpty(); }));
  }
  CHECK(fallbacks == 0);

  // An error reply opens the folder instead, once.
  const auto path = QDir(root.path()).filePath(names.front());
  file_manager.fail = true;
  patchy::ui::reveal_file_in_file_manager(&context, patchy_side, FileRevealMethod::FileManager, path, fallback);
  CHECK(process_events_until([&fallbacks] { return fallbacks == 1; }));
  portal.fail = true;
  patchy::ui::reveal_file_in_file_manager(&context, patchy_side, FileRevealMethod::Portal, path, fallback);
  CHECK(process_events_until([&fallbacks] { return fallbacks == 2; }));
  CHECK(process_events_until([&context] { return context.children().isEmpty(); }));
  QDBusConnection::disconnectFromPeer(client_name);
}

void ui_file_reveal_falls_back_to_the_folder() {
  QObject context;
  int fallbacks = 0;
  const auto fallback = [&fallbacks] { ++fallbacks; };
  // No bus at all: right away, for either method.
  const auto no_bus_name = QStringLiteral("patchy_file_reveal_no_bus");
  const auto no_bus = QDBusConnection::connectToPeer(QStringLiteral("unix:path=/nonexistent/patchy-no-bus"), no_bus_name);
  patchy::ui::reveal_file_in_file_manager(&context, no_bus, FileRevealMethod::FileManager, QStringLiteral("/a.png"),
                                          fallback);
  CHECK(fallbacks == 1);
  patchy::ui::reveal_file_in_file_manager(&context, no_bus, FileRevealMethod::Portal, QStringLiteral("/a.png"),
                                          fallback);
  CHECK(fallbacks == 2);
  QDBusConnection::disconnectFromPeer(no_bus_name);
  // A file the portal cannot be given.
  CHECK(!patchy::ui::portal_open_directory_call(QStringLiteral("/nonexistent/patchy.png"), QStringLiteral("t")));

  // The portal's Response: a failure opens the folder, a cancelled chooser does not, and a
  // request reports once.
  const auto respond = [&](uint code) {
    auto* request = new patchy::ui::FileRevealRequest(&context, fallback);
    request->response(code, {});
    request->finish(false);
  };
  respond(0);
  respond(1);
  CHECK(fallbacks == 2);
  respond(2);
  CHECK(fallbacks == 3);

  // The Flatpak may not talk to the file manager's bus name. (The suite clears FLATPAK_ID.)
  CHECK(patchy::ui::file_reveal_method() == FileRevealMethod::FileManager);
  qputenv("FLATPAK_ID", "com.rtsoft.patchy");
  const auto sandboxed = patchy::ui::file_reveal_method();
  qunsetenv("FLATPAK_ID");
  CHECK(sandboxed == FileRevealMethod::Portal);
  QApplication::processEvents();
}
#endif

}  // namespace

std::vector<patchy::test::TestCase> file_manager_reveal_tests() {
  return {
#if PATCHY_HAVE_QT_DBUS
      {"ui_file_reveal_asks_the_file_manager_to_select_the_file",
       ui_file_reveal_asks_the_file_manager_to_select_the_file},
      {"ui_file_reveal_falls_back_to_the_folder", ui_file_reveal_falls_back_to_the_folder},
#endif
  };
}
