#pragma once

#include <QByteArray>
#include <QDate>
#include <QUrl>
#include <QString>
#include <QStringList>
#include <QTimeZone>

#include <functional>
#include <optional>
#include <vector>

class QLocale;
class QObject;

namespace patchy::ui {

struct UpdateInfo {
  QString platform;
  QString version;
  QUrl download_url;
  // The installer Patchy can fetch and run by itself (Windows; docs/auto-update.md). Set
  // only when the manifest entry carries all of installer_url (https), installer_size and
  // installer_sha256, and its optional installer_min_version does not exclude the running
  // version; otherwise the update is offered as a browser download.
  QUrl installer_url{};
  qint64 installer_size{0};
  QByteArray installer_sha256{};  // lowercase hex
  // Linux only: where an AppImage copy downloads the new release (the permanent manifest
  // key appimage_url in the linux entry; http(s)). Empty when the manifest has none, and
  // the AppImage update prompt then falls back to kAppImageDownloadUrl.
  QUrl appimage_url{};
  // The AppImage an AppImage copy can install by itself (docs/auto-update.md): set only when
  // the linux entry carries all of appimage_install_url (an https GitHub release download of
  // this repository, kAppImageReleaseDownloadPrefix), appimage_install_size and
  // appimage_install_sha256, and its optional appimage_min_version does not exclude the
  // running version.
  QUrl appimage_install_url{};
  qint64 appimage_install_size{0};
  QByteArray appimage_install_sha256{};  // lowercase hex
};

// The GitHub latest-release permalink of the AppImage (a stable asset name, like
// PatchyLinux.flatpak; docs/release-process-github.md).
inline constexpr char kAppImageDownloadUrl[] =
    "https://github.com/SethRobinson/Patchy/releases/latest/download/PatchyLinux.AppImage";
// An AppImage has no publisher signature to check (the Windows installer's second guard),
// so the file it installs must also come from this repository's GitHub releases: a manifest
// edit alone cannot point it at another host.
inline constexpr char kAppImageReleaseDownloadPrefix[] = "https://github.com/SethRobinson/Patchy/releases/download/";

[[nodiscard]] bool update_has_appimage_install(const UpdateInfo& update);

[[nodiscard]] bool update_has_installer(const UpdateInfo& update);

// The file a browser download of `update` fetches directly (GitHub issue 501): the pinned
// installer_url when update_has_installer, else download_url; for an AppImage copy
// (`appimage` true) appimage_url, else kAppImageDownloadUrl. Used by the prompt's Download
// Installer button and the download and install failure boxes.
[[nodiscard]] QUrl update_direct_download_url(const UpdateInfo& update, bool appimage);

enum class UpdateCheckStatus {
  UpdateAvailable,
  NoUpdateAvailable,
  UnsupportedPlatform,
  InvalidManifest,
  MissingPlatform,
  InvalidVersion,
  InvalidDownloadUrl,
  NetworkError,
};

struct UpdateCheckResult {
  UpdateCheckStatus status{UpdateCheckStatus::InvalidManifest};
  std::optional<UpdateInfo> update;
  QString platform;
  QString latest_version;
  QString detail;
  int http_status{0};
};

using UpdateCheckResultCallback = std::function<void(UpdateCheckResult)>;

// False when something else delivers updates, so Patchy must neither check nor offer
// the setting: the web build (the deployed site is always current), a store build
// (CMake PATCHY_STORE_BUILD, for a repository such as Flathub that forbids apps from
// updating themselves), or PATCHY_NO_UPDATE_CHECK=1 in the environment.
[[nodiscard]] bool update_checks_available();
// The manifest entry this build reads first; current_update_platforms() lists every entry
// it reads, most preferred first (docs/auto-update.md).
[[nodiscard]] QString current_update_platform();
[[nodiscard]] QStringList current_update_platforms();
// The Windows rule behind current_update_platforms(), separate so every platform can test
// it. An ARM64 build reads "windows-arm64" only. An x64 build reads "windows", except on an
// ARM64 PC (Windows runs it emulated): there it reads "windows-arm64" first, so its next
// update installs the native build, and "windows" when the manifest has no ARM64 entry.
[[nodiscard]] QStringList windows_update_platforms(bool build_is_arm64, bool machine_is_arm64);
// The macOS rule, separate for the same reason. An Apple silicon build reads "macos"; an
// Intel (x86_64) build reads "macos-x64" only, so it is never offered the Apple silicon dmg.
[[nodiscard]] QStringList mac_update_platforms(bool build_is_x64);
[[nodiscard]] QUrl update_manifest_url();
[[nodiscard]] bool update_version_is_newer(const QString& latest_version, const QString& current_version);
[[nodiscard]] UpdateCheckResult inspect_update_manifest(const QByteArray& json, const QString& platform,
                                                        const QString& current_version);
// Reads the first of `platforms` the manifest has an entry for; MissingPlatform (naming the
// first) when it has none of them.
[[nodiscard]] UpdateCheckResult inspect_update_manifest(const QByteArray& json, const QStringList& platforms,
                                                        const QString& current_version);
[[nodiscard]] std::optional<UpdateInfo> parse_update_manifest(const QByteArray& json, const QString& platform,
                                                              const QString& current_version);
// The interval gate for the startup check (GitHub issues 92 and 189): true when
// `interval_days` is 0 (every launch), no check is recorded, the record lies in the future
// (the clock moved back), or that many calendar days have passed in `zone` since the
// recorded check. Calendar days, not 24-hour spans, so "Daily" checks on the first launch of
// each day however early it is. Times are UTC seconds since the epoch; the three-argument
// form uses the local time zone.
[[nodiscard]] bool startup_update_check_due(int interval_days, qint64 last_check_secs, qint64 now_secs,
                                            const QTimeZone& zone);
[[nodiscard]] bool startup_update_check_due(int interval_days, qint64 last_check_secs, qint64 now_secs);
// Whether the startup check should raise the update prompt for `version`: not when the user
// ticked "Don't ask again" for it (`skipped_version`) or for a later one. A stored value
// that is empty or not a version never hides a prompt.
[[nodiscard]] bool update_prompt_wanted(const QString& version, const QString& skipped_version);
void request_update_check(QObject* owner, QString current_version, UpdateCheckResultCallback callback);
// One-line user-facing summary of a check result ("Patchy is up to date (0.80).").
[[nodiscard]] QString update_check_status_text(const UpdateCheckResult& result);

// Release notes in the update prompt (GitHub issue 794; docs/auto-update.md, "Release notes in
// the prompt"). They come from one small JSON file, packaging/update_info.json, beside the
// manifest's folder; the release step writes it (scripts/release/write-update-info.ps1). Its
// path and keys are permanent from 1.51 on:
//   {"format": 1, "releases": [{"version": "1.50", "date": "2026-12-09",
//                               "notes": {"en": "<Markdown>", "pt-BR": "..."}}, ...]}
struct ReleaseNotesSection {
  QString version;
  QDate date;        // invalid when the file has none or an unreadable one
  QString markdown;  // the notes in the chosen language, without a heading
};

// The prompt lists at most this many versions; past it, it points to the full list.
inline constexpr int kReleaseNotesMaxVersions = 10;
// How long the prompt waits for the notes before it says they could not be loaded.
inline constexpr int kReleaseNotesTimeoutMs = 6000;
// A larger answer is not the notes file: the download stops and counts as a failure.
inline constexpr qint64 kReleaseNotesMaxBytes = qint64{1024} * 1024;
// The notes file, relative to the folder of latest_version.json. Permanent.
inline constexpr char kReleaseNotesFilePath[] = "packaging/update_info.json";
inline constexpr char kAllReleaseNotesUrl[] = "https://github.com/SethRobinson/Patchy/releases";
// Relative links inside the notes resolve against the repository's files on GitHub.
inline constexpr char kReleaseNotesLinkBaseUrl[] = "https://github.com/SethRobinson/Patchy/blob/main/";

// The usable releases in an update_info.json body, in file order, the first of a repeated
// version only. `language` is the UI language ("pt_BR", "pt-BR", "de"): each release takes its
// notes for that tag, else its base language ("pt"), else "en"; one with none of them, or with
// no usable version, is skipped. Anything else wrong with an entry skips that entry; a body that
// is not a JSON object with a "releases" array gives none. Unknown keys and a higher "format"
// are ignored, so a newer file still reads.
[[nodiscard]] std::vector<ReleaseNotesSection> parse_update_info(const QByteArray& json, const QString& language);

struct ReleaseNotesSelection {
  std::vector<ReleaseNotesSection> sections;  // newest first
  bool more_versions{false};                  // versions were left out (the cap, or older than the file reaches)
};
// Every section newer than `installed` and not newer than `latest`, newest first, one per
// version (the first of a repeated version wins), at most `max_versions` of them.
// more_versions is set when the cap cut some, or when the file does not reach back to the
// installed version (none of its versions is `installed` or older, and its oldest is not the
// very next one, as 1.40 is after 1.39).
[[nodiscard]] ReleaseNotesSelection select_release_notes(const std::vector<ReleaseNotesSection>& sections,
                                                         const QString& installed, const QString& latest,
                                                         int max_versions = kReleaseNotesMaxVersions);
// The heading date in `locale`'s long form without the weekday ("December 9, 2026",
// "9. Dezember 2026"); empty for an invalid date.
[[nodiscard]] QString release_notes_date_text(const QDate& date, const QLocale& locale);
// packaging/update_info.json beside the manifest (update_manifest_url), so
// PATCHY_UPDATE_MANIFEST_URL redirects the notes too.
[[nodiscard]] QUrl release_notes_url();

struct ReleaseNotesResult {
  bool loaded{false};  // false: network failure, timeout, an unusable file, or nothing to show
  ReleaseNotesSelection selection;
};
using ReleaseNotesCallback = std::function<void(ReleaseNotesResult)>;
// Fetches the notes between `installed` and `latest` in `language` and calls `callback` once
// on `owner`'s thread, within `timeout_ms`. Never calls it after `owner` is destroyed; the
// request is owned by `owner`, so destroying it cancels it.
void request_release_notes(QObject* owner, const QString& installed, const QString& latest, const QString& language,
                           ReleaseNotesCallback callback, int timeout_ms = kReleaseNotesTimeoutMs);

}  // namespace patchy::ui
