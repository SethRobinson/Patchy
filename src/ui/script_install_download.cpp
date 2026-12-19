#include "ui/script_install_download.hpp"

#include "ui/host_resolve.hpp"

#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include <utility>

namespace patchy::ui {

namespace {

constexpr int kMaxRedirects = 5;
constexpr int kTransferTimeoutMs = 60000;

std::function<QUrl(const QUrl&)>& url_rewrite() {
  static std::function<QUrl(const QUrl&)> rewrite;
  return rewrite;
}

[[nodiscard]] QString tr_download(const char* text) { return QCoreApplication::translate("ScriptInstall", text); }

}  // namespace

void set_script_install_url_rewrite_for_testing(std::function<QUrl(const QUrl&)> rewrite) {
  url_rewrite() = std::move(rewrite);
}

ScriptInstallDownload::ScriptInstallDownload(QObject* parent) : QObject(parent) {}

ScriptInstallDownload::~ScriptInstallDownload() {
  if (reply_ != nullptr) {
    reply_->abort();
  }
}

bool ScriptInstallDownload::scheme_allowed(const QUrl& url) const {
  const auto scheme = url.scheme().toLower();
  return scheme == QStringLiteral("https") || (allow_http_for_testing_ && scheme == QStringLiteral("http"));
}

void ScriptInstallDownload::start(const QUrl& url, qint64 max_bytes) {
  running_ = true;
  cancelled_ = false;
  too_large_ = false;
  bytes_.clear();
  error_.clear();
  redirects_ = 0;
  total_ = -1;
  max_bytes_ = max_bytes;
  auto target = url;
  allow_http_for_testing_ = false;
  if (const auto& rewrite = url_rewrite(); rewrite) {
    target = rewrite(url);
    allow_http_for_testing_ = true;
  }
  request(target);
}

void ScriptInstallDownload::cancel() {
  if (!running_) {
    return;
  }
  cancelled_ = true;
  if (reply_ != nullptr) {
    reply_->abort();  // reply_finished reports the cancel
    return;
  }
  finish({});
}

void ScriptInstallDownload::request(const QUrl& url) {
  if (!scheme_allowed(url)) {
    finish(tr_download(QT_TRANSLATE_NOOP("ScriptInstall", "The address led to a page that is not https://.")));
    return;
  }
  final_url_ = url;
  if (allow_http_for_testing_) {
    get(url);  // a loopback test server; there is no host to resolve
    return;
  }
  const QPointer<ScriptInstallDownload> self(this);
  resolve_host_first(this, url.host(), [self, url](bool resolved) {
    if (self == nullptr || !self->running_) {
      return;
    }
    if (self->cancelled_) {
      self->finish({});
    } else if (!resolved) {
      self->finish(QCoreApplication::translate("ScriptInstall", "Could not reach %1.").arg(url.host()));
    } else {
      self->get(url);
    }
  });
}

void ScriptInstallDownload::get(const QUrl& url) {
  if (manager_ == nullptr) {
    manager_ = new QNetworkAccessManager(this);
  }
  QNetworkRequest request(url);
  // Redirects are followed by hand: each target must be https and resolves first.
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  request.setTransferTimeout(kTransferTimeoutMs);
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Patchy"));
  bytes_.clear();
  total_ = -1;
  reply_ = manager_->get(request);
  connect(reply_, &QNetworkReply::readyRead, this, &ScriptInstallDownload::read_available);
  connect(reply_, &QNetworkReply::finished, this, &ScriptInstallDownload::reply_finished);
}

void ScriptInstallDownload::read_available() {
  if (reply_ == nullptr) {
    return;
  }
  const auto status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (status >= 300 && status < 400) {
    reply_->readAll();  // a redirect's body; the Location header is what counts
    return;
  }
  if (total_ < 0) {
    const auto length = reply_->header(QNetworkRequest::ContentLengthHeader);
    if (length.isValid()) {
      total_ = length.toLongLong();
      if (total_ > max_bytes_) {
        too_large_ = true;
        reply_->abort();
        return;
      }
    }
  }
  bytes_ += reply_->readAll();
  if (bytes_.size() > max_bytes_) {
    too_large_ = true;
    reply_->abort();
    return;
  }
  emit progress(bytes_.size(), total_);
}

void ScriptInstallDownload::reply_finished() {
  QNetworkReply* reply = reply_;
  reply_ = nullptr;
  if (reply == nullptr) {
    return;
  }
  reply->deleteLater();
  if (cancelled_) {
    finish({});
    return;
  }
  if (too_large_) {
    finish(QCoreApplication::translate("ScriptInstall", "The download is larger than %1 MB.")
               .arg(max_bytes_ / (1024 * 1024)));
    return;
  }
  const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (reply->error() == QNetworkReply::NoError && status >= 300 && status < 400) {
    const auto target = reply->url().resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
    if (++redirects_ > kMaxRedirects || !target.isValid()) {
      finish(tr_download(QT_TRANSLATE_NOOP("ScriptInstall", "The address redirected too many times.")));
      return;
    }
    request(target);
    return;
  }
  read_available();
  if (too_large_) {
    finish(QCoreApplication::translate("ScriptInstall", "The download is larger than %1 MB.")
               .arg(max_bytes_ / (1024 * 1024)));
    return;
  }
  if (reply->error() != QNetworkReply::NoError) {
    finish(status > 0 ? QCoreApplication::translate("ScriptInstall", "The server answered %1 for %2.")
                            .arg(status)
                            .arg(reply->url().toDisplayString())
                      : QCoreApplication::translate("ScriptInstall", "Could not download %1: %2")
                            .arg(reply->url().toDisplayString(), reply->errorString()));
    return;
  }
  finish({});
}

void ScriptInstallDownload::finish(const QString& error) {
  if (!running_) {
    return;
  }
  running_ = false;
  error_ = error;
  if (!error.isEmpty() || cancelled_) {
    bytes_.clear();
  }
  emit finished();
}

}  // namespace patchy::ui
