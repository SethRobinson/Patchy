#include "ui/update_checker.hpp"

#include "ui/host_resolve.hpp"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <QVariant>
#include <QtGlobal>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace patchy::ui {
namespace {

#ifdef Q_OS_WIN
// The processor Windows itself runs on. IsWow64Process2 reports it for an emulated x64
// process too, where PROCESSOR_ARCHITECTURE says AMD64.
bool windows_machine_is_arm64() {
  USHORT process_machine = IMAGE_FILE_MACHINE_UNKNOWN;
  USHORT native_machine = IMAGE_FILE_MACHINE_UNKNOWN;
  return IsWow64Process2(GetCurrentProcess(), &process_machine, &native_machine) != FALSE &&
         native_machine == IMAGE_FILE_MACHINE_ARM64;
}
#endif

std::optional<std::vector<std::int64_t>> parse_dotted_version(QString version) {
  version = version.trimmed();
  if (version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
    version.remove(0, 1);
  }
  if (version.isEmpty()) {
    return std::nullopt;
  }

  std::vector<std::int64_t> parts;
  for (const auto& part : version.split(QLatin1Char('.'))) {
    if (part.isEmpty()) {
      return std::nullopt;
    }
    bool ok = false;
    const auto value = part.toLongLong(&ok);
    if (!ok || value < 0) {
      return std::nullopt;
    }
    parts.push_back(value);
  }
  return parts;
}

bool is_download_url_usable(const QUrl& url) {
  if (!url.isValid() || url.isRelative()) {
    return false;
  }
  const auto scheme = url.scheme();
  return scheme == QStringLiteral("http") || scheme == QStringLiteral("https");
}

// A file the update can install by itself, pinned by the manifest: the Windows installer
// (installer_url, installer_size, installer_sha256, installer_min_version) or the AppImage
// (appimage_install_url, appimage_install_size, appimage_install_sha256,
// appimage_min_version). Every key name is permanent. All three or none: a partial or
// malformed set leaves the update a browser download.
struct PinnedDownload {
  QUrl url;
  qint64 size{0};
  QByteArray sha256;  // lowercase hex
};

std::optional<PinnedDownload> read_pinned_download(const QJsonObject& platform_entry, const QString& current_version,
                                                   const QString& prefix, const QString& min_version_key) {
  // The remote off switch: the min-version key names the oldest running version allowed to
  // install by itself. Older copies keep the browser download, so a release whose
  // self-update turns out broken is switched back from the manifest alone, while fixed
  // versions carry on. A value that does not parse switches it off for everyone.
  const auto min_version = platform_entry.value(min_version_key);
  if (!min_version.isUndefined()) {
    const auto required = min_version.toString().trimmed();
    if (!parse_dotted_version(required).has_value() || update_version_is_newer(required, current_version)) {
      return std::nullopt;
    }
  }
  const QUrl url(platform_entry.value(prefix + QStringLiteral("_url")).toString().trimmed());
  const auto size = static_cast<qint64>(platform_entry.value(prefix + QStringLiteral("_size")).toDouble(0.0));
  const auto sha256 = platform_entry.value(prefix + QStringLiteral("_sha256")).toString().trimmed().toLower().toLatin1();
  // https only. A manifest named by PATCHY_UPDATE_MANIFEST_URL (tests, a local trial of the
  // whole update) may also use http: whoever sets that variable already chooses the manifest
  // and with it the checksum.
  const bool scheme_ok =
      url.scheme() == QStringLiteral("https") ||
      (url.scheme() == QStringLiteral("http") && qEnvironmentVariableIsSet("PATCHY_UPDATE_MANIFEST_URL"));
  // A size no installer has: the download is capped at the pinned size, so the pin itself
  // must be sane.
  constexpr qint64 kLargestInstallerBytes = qint64{2} * 1024 * 1024 * 1024;
  if (!url.isValid() || !scheme_ok || url.host().isEmpty() || size <= 0 || size > kLargestInstallerBytes ||
      sha256.size() != 64 || QByteArray::fromHex(sha256).toHex() != sha256) {
    return std::nullopt;
  }
  return PinnedDownload{url, size, sha256};
}

void read_installer_fields(const QJsonObject& platform_entry, const QString& current_version, UpdateInfo& update) {
  const auto pinned = read_pinned_download(platform_entry, current_version, QStringLiteral("installer"),
                                           QStringLiteral("installer_min_version"));
  if (pinned.has_value()) {
    update.installer_url = pinned->url;
    update.installer_size = pinned->size;
    update.installer_sha256 = pinned->sha256;
  }
}

void read_appimage_install_fields(const QJsonObject& platform_entry, const QString& current_version,
                                  UpdateInfo& update) {
  const auto pinned = read_pinned_download(platform_entry, current_version, QStringLiteral("appimage_install"),
                                           QStringLiteral("appimage_min_version"));
  if (!pinned.has_value()) {
    return;
  }
  // No publisher signature backs an AppImage, so its source is pinned too: this repository's
  // GitHub release downloads (kAppImageReleaseDownloadPrefix). A manifest chosen through
  // PATCHY_UPDATE_MANIFEST_URL (a local trial) may name any host, as for the scheme.
  if (!qEnvironmentVariableIsSet("PATCHY_UPDATE_MANIFEST_URL") &&
      !pinned->url.toString().startsWith(QString::fromLatin1(kAppImageReleaseDownloadPrefix))) {
    return;
  }
  update.appimage_install_url = pinned->url;
  update.appimage_install_size = pinned->size;
  update.appimage_install_sha256 = pinned->sha256;
}

QUrl cache_busted_manifest_url() {
  auto url = update_manifest_url();
  QUrlQuery query(url);
  query.addQueryItem(QStringLiteral("patchy_check"), QString::number(QDateTime::currentSecsSinceEpoch()));
  url.setQuery(query);
  return url;
}

}  // namespace

bool update_has_installer(const UpdateInfo& update) {
  return update.installer_url.isValid() && !update.installer_url.isEmpty() && update.installer_size > 0 &&
         !update.installer_sha256.isEmpty();
}

bool update_has_appimage_install(const UpdateInfo& update) {
  return update.appimage_install_url.isValid() && !update.appimage_install_url.isEmpty() &&
         update.appimage_install_size > 0 && !update.appimage_install_sha256.isEmpty();
}

QUrl update_direct_download_url(const UpdateInfo& update, bool appimage) {
  if (appimage) {
    return update.appimage_url.isEmpty() ? QUrl(QString::fromLatin1(kAppImageDownloadUrl)) : update.appimage_url;
  }
  return update_has_installer(update) ? update.installer_url : update.download_url;
}

bool update_checks_available() {
#if defined(Q_OS_WASM) || defined(PATCHY_STORE_BUILD)
  return false;
#else
  return qEnvironmentVariableIntValue("PATCHY_NO_UPDATE_CHECK") == 0;
#endif
}

QStringList windows_update_platforms(bool build_is_arm64, bool machine_is_arm64) {
  // "windows-arm64" is a permanent manifest key beside "windows" (docs/auto-update.md).
  if (build_is_arm64) {
    return {QStringLiteral("windows-arm64")};
  }
  if (machine_is_arm64) {
    return {QStringLiteral("windows-arm64"), QStringLiteral("windows")};
  }
  return {QStringLiteral("windows")};
}

QStringList mac_update_platforms(bool build_is_x64) {
  // "macos-x64" is a permanent manifest key beside "macos" (docs/auto-update.md). An Intel
  // build never reads "macos": that entry names the Apple silicon dmg, which it cannot run.
  return {build_is_x64 ? QStringLiteral("macos-x64") : QStringLiteral("macos")};
}

QStringList current_update_platforms() {
#if defined(Q_OS_WIN)
#if defined(Q_PROCESSOR_ARM_64)
  return windows_update_platforms(true, true);
#else
  return windows_update_platforms(false, windows_machine_is_arm64());
#endif
#elif defined(Q_OS_MACOS)
#if defined(Q_PROCESSOR_X86_64)
  return mac_update_platforms(true);
#else
  return mac_update_platforms(false);
#endif
#elif defined(Q_OS_LINUX)
  return {QStringLiteral("linux")};
#else
  return {};
#endif
}

QString current_update_platform() {
  const auto platforms = current_update_platforms();
  return platforms.isEmpty() ? QString() : platforms.front();
}

QUrl update_manifest_url() {
  // Test and diagnostics knob: point the startup check at another manifest (a local
  // server, or an unresolvable host to hold a lookup open; see docs/visual-qa.md).
  const auto override_url = qEnvironmentVariable("PATCHY_UPDATE_MANIFEST_URL");
  if (!override_url.isEmpty()) {
    return QUrl(override_url);
  }
  return QUrl(QStringLiteral("https://raw.githubusercontent.com/SethRobinson/Patchy/main/latest_version.json"));
}

bool update_version_is_newer(const QString& latest_version, const QString& current_version) {
  const auto latest_parts = parse_dotted_version(latest_version);
  const auto current_parts = parse_dotted_version(current_version);
  if (!latest_parts.has_value() || !current_parts.has_value()) {
    return false;
  }

  const auto count = std::max(latest_parts->size(), current_parts->size());
  for (std::size_t index = 0; index < count; ++index) {
    const auto latest_part = index < latest_parts->size() ? (*latest_parts)[index] : 0;
    const auto current_part = index < current_parts->size() ? (*current_parts)[index] : 0;
    if (latest_part != current_part) {
      return latest_part > current_part;
    }
  }
  return false;
}

bool startup_update_check_due(int interval_days, qint64 last_check_secs, qint64 now_secs, const QTimeZone& zone) {
  if (interval_days <= 0 || last_check_secs <= 0 || last_check_secs > now_secs) {
    return true;
  }
  const auto last_day = QDateTime::fromSecsSinceEpoch(last_check_secs, zone).date();
  const auto today = QDateTime::fromSecsSinceEpoch(now_secs, zone).date();
  return last_day.daysTo(today) >= interval_days;
}

bool startup_update_check_due(int interval_days, qint64 last_check_secs, qint64 now_secs) {
  return startup_update_check_due(interval_days, last_check_secs, now_secs, QTimeZone(QTimeZone::LocalTime));
}

bool update_prompt_wanted(const QString& version, const QString& skipped_version) {
  if (!parse_dotted_version(skipped_version).has_value()) {
    return true;
  }
  return update_version_is_newer(version, skipped_version);
}

std::optional<UpdateInfo> parse_update_manifest(const QByteArray& json, const QString& platform,
                                                const QString& current_version) {
  return inspect_update_manifest(json, platform, current_version).update;
}

UpdateCheckResult inspect_update_manifest(const QByteArray& json, const QString& platform,
                                          const QString& current_version) {
  UpdateCheckResult result;
  result.platform = platform;

  if (platform.isEmpty()) {
    result.status = UpdateCheckStatus::UnsupportedPlatform;
    return result;
  }

  QJsonParseError parse_error;
  const auto document = QJsonDocument::fromJson(json, &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
    result.status = UpdateCheckStatus::InvalidManifest;
    result.detail = parse_error.errorString();
    return result;
  }

  const auto platforms = document.object().value(QStringLiteral("platforms")).toObject();
  if (platforms.isEmpty()) {
    result.status = UpdateCheckStatus::InvalidManifest;
    result.detail = QStringLiteral("missing platforms");
    return result;
  }
  const auto platform_entry = platforms.value(platform).toObject();
  if (platform_entry.isEmpty()) {
    result.status = UpdateCheckStatus::MissingPlatform;
    return result;
  }

  const auto latest_version = platform_entry.value(QStringLiteral("version")).toString().trimmed();
  const auto download_url = QUrl(platform_entry.value(QStringLiteral("download_url")).toString().trimmed());
  result.latest_version = latest_version;
  if (latest_version.isEmpty() || !parse_dotted_version(latest_version).has_value() ||
      !parse_dotted_version(current_version).has_value()) {
    result.status = UpdateCheckStatus::InvalidVersion;
    return result;
  }
  if (!is_download_url_usable(download_url)) {
    result.status = UpdateCheckStatus::InvalidDownloadUrl;
    return result;
  }

  if (!update_version_is_newer(latest_version, current_version)) {
    result.status = UpdateCheckStatus::NoUpdateAvailable;
    return result;
  }

  result.status = UpdateCheckStatus::UpdateAvailable;
  result.update = UpdateInfo{platform, latest_version, download_url};
  read_installer_fields(platform_entry, current_version, *result.update);
  read_appimage_install_fields(platform_entry, current_version, *result.update);
  if (const QUrl appimage_url(platform_entry.value(QStringLiteral("appimage_url")).toString().trimmed());
      is_download_url_usable(appimage_url)) {
    result.update->appimage_url = appimage_url;
  }
  return result;
}

UpdateCheckResult inspect_update_manifest(const QByteArray& json, const QStringList& platforms,
                                          const QString& current_version) {
  if (platforms.isEmpty()) {
    return inspect_update_manifest(json, QString(), current_version);
  }
  for (const auto& platform : platforms) {
    auto result = inspect_update_manifest(json, platform, current_version);
    if (result.status != UpdateCheckStatus::MissingPlatform) {
      return result;
    }
  }
  return inspect_update_manifest(json, platforms.front(), current_version);
}

namespace {

UpdateCheckResult network_error_result() {
  UpdateCheckResult result;
  result.status = UpdateCheckStatus::NetworkError;
  result.platform = current_update_platform();
  return result;
}

void start_manifest_request(const QPointer<QObject>& owner_guard, const QUrl& url, QString current_version,
                            UpdateCheckResultCallback callback) {
  QObject* owner = owner_guard.data();
  if (owner == nullptr) {
    return;
  }
  auto* manager = new QNetworkAccessManager(owner);
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  request.setRawHeader("Cache-Control", "no-cache");
  request.setRawHeader("Pragma", "no-cache");
  request.setTransferTimeout(10000);

  auto* reply = manager->get(request);
  QObject::connect(reply, &QNetworkReply::finished, owner,
                   [reply, manager, owner_guard, current_version = std::move(current_version),
                    callback = std::move(callback)]() mutable {
                     UpdateCheckResult result;
                     if (reply->error() == QNetworkReply::NoError) {
                       result = inspect_update_manifest(reply->readAll(), current_update_platforms(), current_version);
                     } else {
                       result = network_error_result();
                       result.detail = reply->errorString();
                       result.http_status =
                           reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                     }
                     if (owner_guard != nullptr) {
                       callback(std::move(result));
                     }
                     reply->deleteLater();
                     manager->deleteLater();
                   });
}

}  // namespace

void request_update_check(QObject* owner, QString current_version, UpdateCheckResultCallback callback) {
  if (owner == nullptr || !callback) {
    return;
  }
  const QPointer<QObject> owner_guard(owner);
  const auto url = cache_busted_manifest_url();
  // The host resolves on a detached thread first (GitHub issue 48; host_resolve.hpp).
  resolve_host_first(owner, url.host(),
                     [owner_guard, url, current_version = std::move(current_version),
                      callback = std::move(callback)](bool resolved) mutable {
                       if (owner_guard == nullptr) {
                         return;
                       }
                       if (resolved) {
                         start_manifest_request(owner_guard, url, std::move(current_version), std::move(callback));
                       } else {
                         callback(network_error_result());
                       }
                     });
}

QString update_check_status_text(const UpdateCheckResult& result) {
  switch (result.status) {
    case UpdateCheckStatus::UpdateAvailable:
      if (result.update.has_value()) {
        return QObject::tr("Update available: Patchy %1.").arg(result.update->version);
      }
      return QObject::tr("Update available.");
    case UpdateCheckStatus::NoUpdateAvailable:
      if (!result.latest_version.isEmpty()) {
        return QObject::tr("Patchy is up to date (%1).").arg(result.latest_version);
      }
      return QObject::tr("Patchy is up to date.");
    case UpdateCheckStatus::UnsupportedPlatform:
      return QObject::tr("Update checks are not supported on this platform.");
    case UpdateCheckStatus::MissingPlatform:
      if (!result.platform.isEmpty()) {
        return QObject::tr("Update check failed: no manifest entry for %1.").arg(result.platform);
      }
      return QObject::tr("Update check failed: no manifest entry for this platform.");
    case UpdateCheckStatus::InvalidManifest:
      return QObject::tr("Update check failed: invalid update manifest.");
    case UpdateCheckStatus::InvalidVersion:
      return QObject::tr("Update check failed: invalid version data.");
    case UpdateCheckStatus::InvalidDownloadUrl:
      return QObject::tr("Update check failed: invalid download URL.");
    case UpdateCheckStatus::NetworkError:
      if (result.http_status > 0 && !result.detail.isEmpty()) {
        return QObject::tr("Update check failed: HTTP %1 (%2).").arg(result.http_status).arg(result.detail);
      }
      if (result.http_status > 0) {
        return QObject::tr("Update check failed: HTTP %1.").arg(result.http_status);
      }
      if (!result.detail.isEmpty()) {
        return QObject::tr("Update check failed: %1.").arg(result.detail);
      }
      return QObject::tr("Update check failed.");
  }
  return QObject::tr("Update check failed.");
}

// Release notes for the update prompt (update_checker.hpp; docs/auto-update.md).
namespace {

bool same_version(const QString& a, const QString& b) {
  return !update_version_is_newer(a, b) && !update_version_is_newer(b, a);
}

// True when `next` is the version right after `version`: same parts but the last, which is one
// higher (1.39 then 1.40, 1.9 then 1.10).
bool version_follows(const QString& version, const QString& next) {
  const auto a = parse_dotted_version(version);
  const auto b = parse_dotted_version(next);
  if (!a.has_value() || !b.has_value() || a->size() != b->size() || a->empty()) {
    return false;
  }
  const auto last = a->size() - 1;
  return std::equal(a->begin(), a->begin() + static_cast<std::ptrdiff_t>(last), b->begin()) &&
         (*b)[last] == (*a)[last] + 1;
}

// "pt_BR" and "PT-br" both as "pt-br", for comparing language tags.
QString language_key(QString tag) {
  return tag.trimmed().replace(QLatin1Char('_'), QLatin1Char('-')).toLower();
}

// The notes for the first of `candidates` (lowercase tags) that `notes` has as a non-empty
// string; empty when none.
QString notes_for_language(const QJsonObject& notes, const QStringList& candidates) {
  for (const auto& candidate : candidates) {
    for (auto it = notes.begin(); it != notes.end(); ++it) {
      if (language_key(it.key()) != candidate || !it.value().isString()) {
        continue;
      }
      const auto text = it.value().toString().trimmed();
      if (!text.isEmpty()) {
        return text;
      }
    }
  }
  return {};
}

}  // namespace

std::vector<ReleaseNotesSection> parse_update_info(const QByteArray& json, const QString& language) {
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(json, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject()) {
    return {};
  }
  const auto releases = document.object().value(QStringLiteral("releases"));
  if (!releases.isArray()) {
    return {};
  }
  // The UI language's full tag, its base language, then English.
  QStringList candidates;
  const auto full = language_key(language);
  if (!full.isEmpty()) {
    candidates.push_back(full);
    if (const auto dash = full.indexOf(QLatin1Char('-')); dash > 0) {
      candidates.push_back(full.left(dash));
    }
  }
  candidates.push_back(QStringLiteral("en"));
  candidates.removeDuplicates();

  std::vector<ReleaseNotesSection> sections;
  for (const auto& value : releases.toArray()) {
    if (!value.isObject()) {
      continue;
    }
    const auto entry = value.toObject();
    const auto version_value = entry.value(QStringLiteral("version"));
    if (!version_value.isString()) {
      continue;
    }
    auto version = version_value.toString().trimmed();
    if (version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
      version.remove(0, 1);
    }
    if (!parse_dotted_version(version).has_value()) {
      continue;
    }
    const bool repeated = std::any_of(sections.begin(), sections.end(),
                                      [&version](const auto& kept) { return same_version(kept.version, version); });
    if (repeated) {
      continue;
    }
    const auto notes = entry.value(QStringLiteral("notes"));
    if (!notes.isObject()) {
      continue;
    }
    auto markdown = notes_for_language(notes.toObject(), candidates);
    if (markdown.isEmpty()) {
      continue;
    }
    ReleaseNotesSection section;
    section.version = version;
    section.markdown = std::move(markdown);
    if (const auto date = entry.value(QStringLiteral("date")); date.isString()) {
      section.date = QDate::fromString(date.toString().trimmed(), Qt::ISODate);
    }
    sections.push_back(std::move(section));
  }
  return sections;
}

ReleaseNotesSelection select_release_notes(const std::vector<ReleaseNotesSection>& sections, const QString& installed,
                                           const QString& latest, int max_versions) {
  ReleaseNotesSelection selection;
  bool reaches_installed = false;
  const ReleaseNotesSection* oldest = nullptr;
  for (const auto& section : sections) {
    if (!parse_dotted_version(section.version).has_value()) {
      continue;
    }
    if (oldest == nullptr || update_version_is_newer(oldest->version, section.version)) {
      oldest = &section;
    }
    if (!update_version_is_newer(section.version, installed)) {
      reaches_installed = true;
      continue;
    }
    if (update_version_is_newer(section.version, latest)) {
      continue;
    }
    const bool repeated = std::any_of(selection.sections.begin(), selection.sections.end(),
                                      [&section](const auto& kept) { return same_version(kept.version, section.version); });
    if (!repeated) {
      selection.sections.push_back(section);
    }
  }
  std::stable_sort(selection.sections.begin(), selection.sections.end(),
                   [](const auto& a, const auto& b) { return update_version_is_newer(a.version, b.version); });
  if (oldest != nullptr && version_follows(installed, oldest->version)) {
    reaches_installed = true;
  }
  if (!selection.sections.empty() && !reaches_installed) {
    selection.more_versions = true;
  }
  const auto cap = static_cast<std::size_t>(std::max(max_versions, 1));
  if (selection.sections.size() > cap) {
    selection.sections.resize(cap);
    selection.more_versions = true;
  }
  return selection;
}

QString release_notes_date_text(const QDate& date, const QLocale& locale) {
  if (!date.isValid()) {
    return {};
  }
  // The long format without its weekday: "dddd, MMMM d, yyyy" becomes "MMMM d, yyyy",
  // "yyyy年M月d日dddd" becomes "yyyy年M月d日". The separator after the weekday goes with it.
  auto format = locale.dateFormat(QLocale::LongFormat);
  static const QRegularExpression weekday(QStringLiteral(R"(d{4}[\s,\x{060C}]*)"));
  format.remove(weekday);
  static const QRegularExpression trailing(QStringLiteral(R"([\s,\x{060C}]+$)"));
  format.remove(trailing);
  if (!format.contains(QLatin1Char('y'))) {
    return locale.toString(date, QLocale::ShortFormat);
  }
  return locale.toString(date, format.trimmed());
}

QUrl release_notes_url() {
  auto url = update_manifest_url().resolved(QUrl(QString::fromLatin1(kReleaseNotesFilePath)));
  url.setQuery(QString());
  url.setFragment(QString());
  return url;
}

void request_release_notes(QObject* owner, const QString& installed, const QString& latest, const QString& language,
                           ReleaseNotesCallback callback, int timeout_ms) {
  if (owner == nullptr || !callback) {
    return;
  }
  struct Fetch {
    ReleaseNotesCallback callback;
    QString installed;
    QString latest;
    QString language;
    bool done{false};
    QPointer<QNetworkAccessManager> manager;
  };
  auto fetch = std::make_shared<Fetch>();
  fetch->callback = std::move(callback);
  fetch->installed = installed;
  fetch->latest = latest;
  fetch->language = language;

  // Called once: with the body, or with nothing on any failure.
  const auto finish = [fetch](const std::optional<QByteArray>& body) {
    if (fetch->done) {
      return;
    }
    fetch->done = true;
    ReleaseNotesResult result;
    if (body.has_value()) {
      result.selection =
          select_release_notes(parse_update_info(*body, fetch->language), fetch->installed, fetch->latest);
      result.loaded = !result.selection.sections.empty();
    }
    if (fetch->manager != nullptr) {
      fetch->manager->deleteLater();
    }
    auto callback_copy = std::move(fetch->callback);
    callback_copy(std::move(result));
  };

  // One deadline for the lookup and the download: the prompt never waits long.
  QTimer::singleShot(timeout_ms, owner, [finish] { finish(std::nullopt); });

  const QPointer<QObject> owner_guard(owner);
  const auto url = release_notes_url();
  resolve_host_first(owner, url.host(), [owner_guard, fetch, finish, url, timeout_ms](bool resolved) {
    if (owner_guard == nullptr || fetch->done) {
      return;
    }
    if (!resolved) {
      finish(std::nullopt);
      return;
    }
    auto* manager = new QNetworkAccessManager(owner_guard.data());
    fetch->manager = manager;
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setTransferTimeout(timeout_ms);
    auto* reply = manager->get(request);
    auto too_large = std::make_shared<bool>(false);
    // Anything over the cap is not the notes file: stop reading and fail.
    QObject::connect(reply, &QNetworkReply::downloadProgress, owner_guard.data(),
                     [reply, too_large](qint64 received, qint64 total) {
                       if (received > kReleaseNotesMaxBytes || total > kReleaseNotesMaxBytes) {
                         *too_large = true;
                         reply->abort();
                       }
                     });
    QObject::connect(reply, &QNetworkReply::finished, owner_guard.data(), [reply, finish, too_large] {
      reply->deleteLater();
      if (*too_large || reply->error() != QNetworkReply::NoError) {
        finish(std::nullopt);
        return;
      }
      auto body = reply->read(kReleaseNotesMaxBytes + 1);
      if (body.size() > kReleaseNotesMaxBytes) {
        finish(std::nullopt);
        return;
      }
      finish(std::move(body));
    });
  });
}

}  // namespace patchy::ui
