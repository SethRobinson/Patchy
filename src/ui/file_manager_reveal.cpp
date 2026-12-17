#include "ui/file_manager_reveal.hpp"

#include "ui/portal_color_pick.hpp"

#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QStringList>
#include <QUrl>
#include <QVariant>

#include <fcntl.h>

#include <utility>

namespace patchy::ui {

namespace {

constexpr auto kFileManagerService = "org.freedesktop.FileManager1";
constexpr auto kFileManagerPath = "/org/freedesktop/FileManager1";
constexpr auto kPortalService = "org.freedesktop.portal.Desktop";
constexpr auto kPortalPath = "/org/freedesktop/portal/desktop";
constexpr auto kOpenUriInterface = "org.freedesktop.portal.OpenURI";
constexpr auto kRequestInterface = "org.freedesktop.portal.Request";

}  // namespace

FileRevealRequest::FileRevealRequest(QObject* context, std::function<void()> fallback)
    : QObject(context), fallback_(std::move(fallback)) {}

void FileRevealRequest::finish(bool shown) {
  if (finished_) {
    return;
  }
  finished_ = true;
  const auto fallback = std::move(fallback_);
  deleteLater();
  if (!shown && fallback) {
    fallback();
  }
}

void FileRevealRequest::response(uint code, const QVariantMap& results) {
  static_cast<void>(results);
  finish(code < 2);
}

FileRevealMethod file_reveal_method() {
  return qEnvironmentVariableIsSet("FLATPAK_ID") ? FileRevealMethod::Portal : FileRevealMethod::FileManager;
}

QDBusMessage file_manager_show_items_call(const QString& path) {
  auto call = QDBusMessage::createMethodCall(QString::fromLatin1(kFileManagerService),
                                             QString::fromLatin1(kFileManagerPath),
                                             QString::fromLatin1(kFileManagerService), QStringLiteral("ShowItems"));
  // Fully encoded: a raw '#' or '%' in a file name would end or change the path.
  call << QStringList{QString::fromLatin1(QUrl::fromLocalFile(path).toEncoded(QUrl::FullyEncoded))} << QString();
  return call;
}

std::optional<QDBusMessage> portal_open_directory_call(const QString& path, const QString& handle_token) {
  QDBusUnixFileDescriptor file;
  file.giveFileDescriptor(::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC));
  if (!file.isValid()) {
    return std::nullopt;
  }
  auto call = QDBusMessage::createMethodCall(QString::fromLatin1(kPortalService), QString::fromLatin1(kPortalPath),
                                             QString::fromLatin1(kOpenUriInterface), QStringLiteral("OpenDirectory"));
  QVariantMap options;
  options.insert(QStringLiteral("handle_token"), handle_token);
  call << QString() << QVariant::fromValue(file) << options;
  return call;
}

void reveal_file_in_file_manager(QObject* context, QDBusConnection bus, FileRevealMethod method, const QString& path,
                                 std::function<void()> fallback) {
  auto* request = new FileRevealRequest(context, std::move(fallback));
  if (!bus.isConnected()) {
    request->finish(false);
    return;
  }
  std::optional<QDBusMessage> call;
  if (method == FileRevealMethod::Portal) {
    static int request_counter = 0;
    const auto token = QStringLiteral("patchy_reveal_%1").arg(++request_counter);
    call = portal_open_directory_call(path, token);
    // Subscribed before the call: the portal may answer before the method reply arrives. A peer
    // connection (the tests) has no bus name, so no request path to predict.
    if (call.has_value() && !bus.baseService().isEmpty()) {
      bus.connect(QString::fromLatin1(kPortalService), portal_request_path(bus.baseService(), token),
                  QString::fromLatin1(kRequestInterface), QStringLiteral("Response"), request,
                  SLOT(response(uint, QVariantMap)));
    }
  } else {
    call = file_manager_show_items_call(path);
  }
  if (!call.has_value()) {
    request->finish(false);
    return;
  }
  auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(*call), request);
  QObject::connect(watcher, &QDBusPendingCallWatcher::finished, request,
                   [request, method](QDBusPendingCallWatcher* finished) {
                     if (finished->isError()) {
                       request->finish(false);
                     } else if (method == FileRevealMethod::FileManager) {
                       request->finish(true);
                     }
                     // The portal's reply only names the request; its Response ends it.
                   });
}

}  // namespace patchy::ui
