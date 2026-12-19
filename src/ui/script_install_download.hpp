#pragma once

// The download behind Install Script from URL (docs/scripting-packages.md): one GET of
// the address the user typed (script_install_url has made it https), redirects followed
// by hand and only to https addresses, each host resolved first (host_resolve.hpp), the
// body held in memory and cut off past the size cap. Nothing is written to disk here.

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

namespace patchy::ui {

class ScriptInstallDownload : public QObject {
  Q_OBJECT

 public:
  explicit ScriptInstallDownload(QObject* parent = nullptr);
  ~ScriptInstallDownload() override;

  // Starts the download; `finished` follows exactly once (also after cancel()).
  void start(const QUrl& url, qint64 max_bytes);
  void cancel();

  [[nodiscard]] bool running() const { return running_; }
  [[nodiscard]] bool cancelled() const { return cancelled_; }
  // Set once finished: the body (empty on failure), the address it came from after
  // redirects (its last path segment names a raw script), and a translated error.
  [[nodiscard]] const QByteArray& bytes() const { return bytes_; }
  [[nodiscard]] const QUrl& final_url() const { return final_url_; }
  [[nodiscard]] const QString& error() const { return error_; }

 signals:
  // `total` is -1 while the server has not said how large the body is.
  void progress(qint64 received, qint64 total);
  void finished();

 private:
  void request(const QUrl& url);
  void get(const QUrl& url);
  void read_available();
  void reply_finished();
  void finish(const QString& error);
  [[nodiscard]] bool scheme_allowed(const QUrl& url) const;

  QNetworkAccessManager* manager_ = nullptr;
  QPointer<QNetworkReply> reply_;
  QByteArray bytes_;
  QUrl final_url_;
  QString error_;
  qint64 max_bytes_ = 0;
  qint64 total_ = -1;
  int redirects_ = 0;
  bool running_ = false;
  bool cancelled_ = false;
  bool too_large_ = false;
  // Set from the test seam when the download began: the rewritten address may then be a
  // loopback http:// test server, and so may its redirects.
  bool allow_http_for_testing_ = false;
};

// Test seam: when set, start() hands the (https) address to `rewrite` and fetches what
// it returns instead, http:// to a local test server included. Users never reach it;
// script_install_url still refuses every address but https. Pass {} to clear.
void set_script_install_url_rewrite_for_testing(std::function<QUrl(const QUrl&)> rewrite);

}  // namespace patchy::ui
