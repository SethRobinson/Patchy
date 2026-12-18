#pragma once

// Downloads open font families the user picked, one after another, into Patchy's own font store
// (docs/open-fonts.md). One family failing never stops the others, and a family is added only
// when all of its files arrived with their pinned sizes and checksums. Started by a click only:
// "Missing fonts and font downloads" in docs/legal-constraints-scanning.md.

#include "ui/open_font_catalog.hpp"
#include "ui/open_font_install.hpp"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

namespace patchy::ui::open_fonts {

// False in the web version, which has no downloads.
[[nodiscard]] bool downloads_supported();

enum class DownloadState { waiting, downloading, added, failed, cancelled };
enum class DownloadFailure {
  none,
  connection,
  unavailable,
  damaged,
  disk,
  not_loaded,  // the files arrived, but the font system refused one
};

struct FamilyDownload {
  CatalogFamily family;
  DownloadState state{DownloadState::waiting};
  DownloadFailure failure{DownloadFailure::none};
  QString error;          // English diagnostic
  qint64 received{0};     // while downloading
  QStringList families;   // the names the added fonts are listed under (empty when they were there already)
  FontInstallResult install;  // for the user's other programs, when the run asked for it
};

class FontDownloader final : public QObject {
public:
  explicit FontDownloader(std::vector<CatalogFamily> families, QObject* parent = nullptr);
  // Stops a running transfer and deletes what unfinished families left behind.
  ~FontDownloader() override;

  // `changed(index)` after every change to a family, `finished()` when nothing is left to do.
  std::function<void(std::size_t)> changed;
  std::function<void()> finished;

  // Downloads every waiting family; with `retry`, the failed and cancelled ones too. `wanted`
  // limits the run to some families (empty: all); the others keep their state.
  void start(const std::vector<bool>& wanted = {}, bool retry = false);
  void cancel();
  // Also installs every family the next runs add for the user's other programs
  // (ui/open_font_install.hpp). Off by default; the window sets it from its tick box.
  void set_install_for_all_apps(bool install) noexcept { install_for_all_apps_ = install; }
  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] const std::vector<FamilyDownload>& downloads() const noexcept { return downloads_; }

private:
  void next();
  void family_finished(const ModelDownloadResult& result);
  void finish_family(DownloadState state, DownloadFailure failure, QString error);

  std::vector<FamilyDownload> downloads_;
  std::vector<std::size_t> queue_;
  std::size_t current_{0};
  std::shared_ptr<ModelDownload> job_;
  bool running_{false};
  bool cancelled_{false};
  bool install_for_all_apps_{false};
  bool announce_installs_{false};
};

}  // namespace patchy::ui::open_fonts
