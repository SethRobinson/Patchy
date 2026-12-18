#include "ui/open_font_download.hpp"

#include "ui/user_fonts.hpp"

#include <QTimer>

#include <algorithm>
#include <utility>

namespace patchy::ui::open_fonts {
namespace {

QStringList file_names(const CatalogFamily& family, bool with_license) {
  QStringList names;
  for (const auto& font : family.fonts) {
    names.push_back(font.name);
  }
  if (with_license) {
    names.push_back(family.license_file.name);
  }
  return names;
}

DownloadFailure download_failure(ModelDownloadFailure failure) {
  switch (failure) {
    case ModelDownloadFailure::connection:
      return DownloadFailure::connection;
    case ModelDownloadFailure::damaged:
      return DownloadFailure::damaged;
    case ModelDownloadFailure::disk:
      return DownloadFailure::disk;
    case ModelDownloadFailure::unavailable:
    case ModelDownloadFailure::none:
      break;
  }
  return DownloadFailure::unavailable;
}

}  // namespace

bool downloads_supported() {
#ifdef Q_OS_WASM
  return false;
#else
  return true;
#endif
}

FontDownloader::FontDownloader(std::vector<CatalogFamily> families, QObject* parent) : QObject(parent) {
  downloads_.reserve(families.size());
  for (auto& family : families) {
    downloads_.push_back(FamilyDownload{std::move(family), {}, {}, {}, 0, {}, {}});
  }
}

FontDownloader::~FontDownloader() {
  changed = {};
  finished = {};
  if (job_ != nullptr) {
    job_->cancel();
    job_.reset();
  }
  // A failed family keeps its finished files while the dialog is open, so Retry goes on from
  // them; nothing of it stays after that.
  for (const auto& download : downloads_) {
    if (download.state != DownloadState::added) {
      user_fonts::discard_unfinished_open_font(download.family.folder, file_names(download.family, true));
    }
  }
}

void FontDownloader::start(const std::vector<bool>& wanted, bool retry) {
  if (running_) {
    return;
  }
  queue_.clear();
  for (std::size_t i = 0; i < downloads_.size(); ++i) {
    auto& download = downloads_[i];
    const bool picked = i >= wanted.size() || wanted[i];
    const bool again =
        retry && (download.state == DownloadState::failed || download.state == DownloadState::cancelled);
    if (picked && (download.state == DownloadState::waiting || again)) {
      download.state = DownloadState::waiting;
      download.failure = DownloadFailure::none;
      download.error.clear();
      download.received = 0;
      download.install = {};
      queue_.push_back(i);
    }
  }
  running_ = true;
  cancelled_ = false;
  next();
}

void FontDownloader::cancel() {
  if (!running_ || cancelled_) {
    return;
  }
  cancelled_ = true;
  if (job_ != nullptr) {
    const auto job = job_;  // cancel() reports at once, and next() drops the member
    job->cancel();
  }
}

void FontDownloader::next() {
  job_.reset();
  if (queue_.empty()) {
    running_ = false;
    if (std::exchange(announce_installs_, false)) {
      announce_font_installs();
    }
    if (finished) {
      finished();
    }
    return;
  }
  current_ = queue_.front();
  queue_.erase(queue_.begin());
  if (cancelled_) {
    finish_family(DownloadState::cancelled, DownloadFailure::none, {});
    return;
  }
  auto& download = downloads_[current_];
  const auto folder = user_fonts::open_font_folder_path(download.family.folder);
  if (!downloads_supported() || folder.isEmpty()) {
    finish_family(DownloadState::failed, DownloadFailure::disk, QStringLiteral("no font folder"));
    return;
  }
  download.state = DownloadState::downloading;
  if (changed) {
    changed(current_);
  }
  // The license first: a family never arrives without it.
  std::vector<DownloadableModelFile> files{download.family.license_file};
  files.insert(files.end(), download.family.fonts.begin(), download.family.fonts.end());
  auto job = start_model_download(
      this, folder, std::move(files),
      [this](const ModelDownloadProgress& progress) {
        auto& running = downloads_[current_];
        running.received = progress.received;
        if (changed) {
          changed(current_);
        }
      },
      // Queued: the job can finish inside start_model_download (every file was there already).
      [this](ModelDownloadResult result) {
        QTimer::singleShot(0, this, [this, result = std::move(result)] { family_finished(result); });
      });
  job_ = std::move(job);
}

void FontDownloader::family_finished(const ModelDownloadResult& result) {
  if (result.cancelled) {
    finish_family(DownloadState::cancelled, DownloadFailure::none, {});
    return;
  }
  if (!result.ok) {
    const auto failure = download_failure(result.failure);
    if (failure == DownloadFailure::connection) {
      // Neither of two unrelated hosts answered after several tries: the others would each wait
      // through the same tries for the same answer.
      const auto rest = std::exchange(queue_, {});
      for (const auto index : rest) {
        auto& download = downloads_[index];
        download.state = DownloadState::failed;
        download.failure = failure;
        download.error = result.error;
        if (changed) {
          changed(index);
        }
      }
    }
    finish_family(DownloadState::failed, failure, result.error);
    return;
  }
  auto& download = downloads_[current_];
  const auto& family = download.family;
  const auto added = user_fonts::add_open_font_folder(
      family.folder,
      {family.family, license_id(family.license), family.license_file.name, file_names(family, false)});
  if (!added.invalid_names.isEmpty()) {
    const bool record = added.invalid_names.contains(QLatin1String(user_fonts::kOpenFontRecordFileName));
    finish_family(DownloadState::failed, record ? DownloadFailure::disk : DownloadFailure::not_loaded,
                  QStringLiteral("not added: %1").arg(added.invalid_names.join(QStringLiteral(", "))));
    return;
  }
  download.families = added.added_families;
  if (install_for_all_apps_) {
    download.install = install_open_font_family(family);
    if (download.install.state == InstallState::installed ||
        download.install.state == InstallState::already_installed) {
      // Other programs have the family now: it is no longer Patchy's alone.
      auto listed = download.families;
      listed.push_back(user_fonts::open_font_listed_family(family.folder));
      user_fonts::note_families_installed_for_all_apps(listed);
      announce_installs_ = announce_installs_ || download.install.state == InstallState::installed;
    }
  }
  finish_family(DownloadState::added, DownloadFailure::none, {});
}

void FontDownloader::finish_family(DownloadState state, DownloadFailure failure, QString error) {
  auto& download = downloads_[current_];
  download.state = state;
  download.failure = failure;
  download.error = std::move(error);
  if (changed) {
    changed(current_);
  }
  next();
}

}  // namespace patchy::ui::open_fonts
